/* SPDX-License-Identifier: Apache-2.0 */

#include <errno.h>
#include <zephyr/sys/byteorder.h>
#include <zephyr/ztest.h>

#include "common/node.h"
#include "fakes.h"
#include "mac/coord/coord.h"
#include "mac/frame.h"
#include "mac/mac.h"

#define ROUTER_SHORT 0x5678
#define CHILD_SHORT  0x1234
#define OTHER_SHORT  0x4321
#define CHILD_EUI64  0x0807060504030201ULL

/* macTransactionPersistenceTime, 7.68 s */
#define PERSISTENCE_MS 7680

static const uint8_t beacon_req[] = {0x03, 0x08, 0x10, 0xff, 0xff, 0xff, 0xff, 0x07};
static const uint8_t assoc_req[] = {0x23, 0xc8, 0x10, 0x62, 0x1a, 0x78, 0x56, 0xff, 0xff, 0x01,
				    0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x01, 0x80};
/* From CHILD_SHORT, OTHER_SHORT and CHILD_EUI64 */
static const uint8_t child_poll[] = {0x63, 0x88, 0x10, 0x62, 0x1a, 0x78, 0x56, 0x34, 0x12, 0x04};
static const uint8_t other_poll[] = {0x63, 0x88, 0x10, 0x62, 0x1a, 0x78, 0x56, 0x21, 0x43, 0x04};
static const uint8_t ext_poll[] = {0x63, 0xc8, 0x10, 0x62, 0x1a, 0x78, 0x56, 0x01, 0x02,
				   0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x04};
/* Data frames to CHILD_SHORT: payload 0x42 without and with frame pending, and no payload */
static const uint8_t data[] = {0x61, 0x88, 0x00, 0x62, 0x1a, 0x34, 0x12, 0x78, 0x56, 0x42};
static const uint8_t data_pending[] = {0x71, 0x88, 0x00, 0x62, 0x1a,
				       0x34, 0x12, 0x78, 0x56, 0x42};
static const uint8_t empty_data[] = {0x41, 0x88, 0x00, 0x62, 0x1a, 0x34, 0x12, 0x78, 0x56};
/* The child gets the address CHILD_SHORT */
static const uint8_t assoc_rsp[] = {0x63, 0xcc, 0x00, 0x62, 0x1a, 0x01, 0x02, 0x03, 0x04,
				    0x05, 0x06, 0x07, 0x08, 0x77, 0x66, 0x55, 0x44, 0x33,
				    0x22, 0x11, 0x00, 0x02, 0x34, 0x12, 0x00};

static void receive(const uint8_t *frame, size_t len)
{
	inject(frame, len);
	run_stack();
}

/* A data request whose ACK told the child that a frame is waiting */
static void receive_pending(const uint8_t *frame, size_t len)
{
	inject_ack_fpb(frame, len);
	run_stack();
}

static int send_indirect(uint16_t short_addr, uint8_t handle)
{
	static const uint8_t msdu[] = {0x42};
	struct net_buf *buf = msdu_buf(handle, msdu, sizeof(msdu));
	int err;

	zzb_frame_meta(buf)->dst.short_addr = short_addr;
	zzb_frame_meta(buf)->flags |= ZZB_FRAME_INDIRECT;
	err = zzb_mcps_data_req(node, buf);
	if (err) {
		net_buf_unref(buf);
	}

	run_stack();
	return err;
}

ZTEST(zzb_mac_coord, test_start_needs_a_short_address_and_a_receiver)
{
	mac_before(NULL);
	zassert_equal(zzb_mlme_start_req(node), -EINVAL);

	mac_init_sleepy();
	zzb_mlme_set_short_addr(node, ROUTER_SHORT);
	zassert_equal(zzb_mlme_start_req(node), -ENOTSUP);
}

ZTEST(zzb_mac_coord, test_beacon_answers_a_beacon_request)
{
	static const uint8_t payload[] = {0x00, 0x22, 0x84};
	/* Superframe Specification without periodic beacons; the second permits association */
	static const uint8_t closed[] = {0x00, 0x80, 0x00, 0x62, 0x1a, 0x78, 0x56, 0xff,
					 0x0f, 0x00, 0x00, 0x00, 0x22, 0x84};
	static const uint8_t open[] = {0x00, 0x80, 0x00, 0x62, 0x1a, 0x78, 0x56, 0xff,
				       0x8f, 0x00, 0x00, 0x00, 0x22, 0x84};

	zzb_mlme_set_beacon_payload(node, payload, sizeof(payload));
	receive(beacon_req, sizeof(beacon_req));
	zzb_mlme_set_assoc_permit(node, true);
	receive(beacon_req, sizeof(beacon_req));

	zassert_equal(sent_count, 2);
	check_sent(0, closed, sizeof(closed));
	check_sent(1, open, sizeof(open));
	zassert_equal(sent[1].data[2], (uint8_t)(sent[0].data[2] + 1));
	zassert_equal(mcps_data_conf_fake.call_count, 0);
}

ZTEST(zzb_mac_coord, test_requests_that_arrive_together_get_one_beacon)
{
	inject(beacon_req, sizeof(beacon_req));
	inject(beacon_req, sizeof(beacon_req));
	run_stack();

	zassert_equal(sent_count, 1);
}

ZTEST(zzb_mac_coord, test_commands_are_dropped_before_the_start)
{
	mac_before(NULL);
	zzb_mlme_set_assoc_permit(node, true);

	receive(beacon_req, sizeof(beacon_req));
	receive(assoc_req, sizeof(assoc_req));
	receive_pending(child_poll, sizeof(child_poll));

	zassert_equal(sent_count, 0);
	zassert_equal(zzb_mlme_assoc_ind_fake.call_count, 0);
}

/* The node listens on another channel during a scan */
ZTEST(zzb_mac_coord, test_commands_are_dropped_during_a_scan)
{
	zzb_mlme_set_assoc_permit(node, true);
	zassert_ok(zzb_mlme_scan_req(node, BIT(11), 0));
	k_sleep(K_MSEC(10));
	receive(assoc_req, sizeof(assoc_req));
	zassert_equal(zzb_mlme_assoc_ind_fake.call_count, 0);

	k_sleep(K_SECONDS(1));
	receive(assoc_req, sizeof(assoc_req));
	zassert_equal(zzb_mlme_assoc_ind_fake.call_count, 1);
}

ZTEST(zzb_mac_coord, test_association)
{
	receive(assoc_req, sizeof(assoc_req));
	zassert_equal(zzb_mlme_assoc_ind_fake.call_count, 0, "not permitted");

	zzb_mlme_set_assoc_permit(node, true);
	receive(assoc_req, sizeof(assoc_req));
	zassert_equal(zzb_mlme_assoc_ind_fake.call_count, 1);
	zassert_equal(zzb_mlme_assoc_ind_fake.arg1_val, CHILD_EUI64);
	zassert_equal(zzb_mlme_assoc_ind_fake.arg2_val, 0x80);

	zassert_ok(zzb_mlme_assoc_rsp(node, CHILD_EUI64, CHILD_SHORT, ZZB_MAC_STATUS_SUCCESS));
	run_stack();
	zassert_equal(sent_count, 0, "sent before the data request");

	receive_pending(ext_poll, sizeof(ext_poll));
	zassert_equal(sent_count, 1);
	check_sent(0, assoc_rsp, sizeof(assoc_rsp));
	zassert_equal(zzb_mlme_comm_status_ind_fake.call_count, 1);
	zassert_equal(zzb_mlme_comm_status_ind_fake.arg1_val, CHILD_EUI64);
	zassert_equal(zzb_mlme_comm_status_ind_fake.arg2_val, ZZB_MAC_STATUS_SUCCESS);
	zassert_equal(mcps_data_conf_fake.call_count, 0);
}

/* A device that did not hear the ACK of its association request sends it again */
ZTEST(zzb_mac_coord, test_second_association_response_replaces_the_first)
{
	zassert_ok(zzb_mlme_assoc_rsp(node, CHILD_EUI64, OTHER_SHORT, ZZB_MAC_STATUS_SUCCESS));
	zassert_ok(zzb_mlme_assoc_rsp(node, CHILD_EUI64, CHILD_SHORT, ZZB_MAC_STATUS_SUCCESS));

	receive_pending(ext_poll, sizeof(ext_poll));

	zassert_equal(sent_count, 1);
	check_sent(0, assoc_rsp, sizeof(assoc_rsp));
	zassert_equal(zzb_mlme_comm_status_ind_fake.call_count, 1);
}

ZTEST(zzb_mac_coord, test_association_response_expires)
{
	zassert_ok(zzb_mlme_assoc_rsp(node, CHILD_EUI64, CHILD_SHORT, ZZB_MAC_STATUS_SUCCESS));
	k_sleep(K_MSEC(PERSISTENCE_MS + 50));

	zassert_equal(zzb_mlme_comm_status_ind_fake.call_count, 1);
	zassert_equal(zzb_mlme_comm_status_ind_fake.arg2_val, ZZB_MAC_STATUS_TRANSACTION_EXPIRED);
	zassert_equal(sent_count, 0);
}

ZTEST(zzb_mac_coord, test_each_data_request_extracts_one_frame)
{
	zassert_ok(send_indirect(CHILD_SHORT, 1));
	zassert_ok(send_indirect(OTHER_SHORT, 2));
	zassert_ok(send_indirect(CHILD_SHORT, 3));
	zassert_equal(sent_count, 0);
	zassert_equal(mcps_data_conf_fake.call_count, 0);

	receive_pending(child_poll, sizeof(child_poll));
	zassert_equal(sent_count, 1);
	check_sent(0, data_pending, sizeof(data_pending));

	receive_pending(child_poll, sizeof(child_poll));
	zassert_equal(sent_count, 2);
	check_sent(1, data, sizeof(data));

	receive_pending(other_poll, sizeof(other_poll));
	zassert_equal(mcps_data_conf_fake.call_count, 3);
	zassert_equal(mcps_data_conf_fake.arg1_history[0], 1);
	zassert_equal(mcps_data_conf_fake.arg1_history[1], 3);
	zassert_equal(mcps_data_conf_fake.arg1_history[2], 2);
	zassert_equal(mcps_data_conf_fake.arg2_val, ZZB_MAC_STATUS_SUCCESS);
}

ZTEST(zzb_mac_coord, test_unacknowledged_frame_waits_for_the_next_data_request)
{
	zassert_ok(send_indirect(CHILD_SHORT, 1));
	zassert_ok(send_indirect(CHILD_SHORT, 2));
	parent.lost = 1;

	receive_pending(child_poll, sizeof(child_poll));
	zassert_equal(sent_count, 1, "an indirect frame has no MAC retries");
	zassert_equal(mcps_data_conf_fake.call_count, 0);

	receive_pending(child_poll, sizeof(child_poll));
	zassert_equal(sent_count, 2);
	zassert_mem_equal(sent[1].data, sent[0].data, sent[0].len, "same sequence number");
	zassert_equal(mcps_data_conf_fake.call_count, 1);
	zassert_equal(mcps_data_conf_fake.arg1_val, 1);

	receive_pending(child_poll, sizeof(child_poll));
	zassert_equal(mcps_data_conf_fake.arg1_val, 2);
}

ZTEST(zzb_mac_coord, test_frames_expire_one_by_one)
{
	zassert_ok(send_indirect(CHILD_SHORT, 1));
	k_sleep(K_MSEC(1000));
	zassert_ok(send_indirect(OTHER_SHORT, 2));

	k_sleep(K_MSEC(PERSISTENCE_MS - 1000 - 50));
	zassert_equal(mcps_data_conf_fake.call_count, 0);
	k_sleep(K_MSEC(100));
	zassert_equal(mcps_data_conf_fake.call_count, 1);
	zassert_equal(mcps_data_conf_fake.arg1_val, 1);
	zassert_equal(mcps_data_conf_fake.arg2_val, ZZB_MAC_STATUS_TRANSACTION_EXPIRED);

	k_sleep(K_MSEC(1000));
	zassert_equal(mcps_data_conf_fake.call_count, 2);
	zassert_equal(mcps_data_conf_fake.arg1_val, 2);
	zassert_equal(sent_count, 0);
}

/* A failed attempt does not extend the life of a frame */
ZTEST(zzb_mac_coord, test_unacknowledged_frame_keeps_its_deadline)
{
	zassert_ok(send_indirect(CHILD_SHORT, 1));
	k_sleep(K_MSEC(PERSISTENCE_MS - 100));
	parent.lost = 1;
	receive_pending(child_poll, sizeof(child_poll));
	zassert_equal(mcps_data_conf_fake.call_count, 0);

	k_sleep(K_MSEC(150));
	zassert_equal(mcps_data_conf_fake.call_count, 1);
	zassert_equal(mcps_data_conf_fake.arg2_val, ZZB_MAC_STATUS_TRANSACTION_EXPIRED);
}

ZTEST(zzb_mac_coord, test_full_queue_refuses_a_frame)
{
	for (int i = 0; i < CONFIG_ZZB_MAC_INDIRECT_COUNT; i++) {
		zassert_ok(send_indirect(CHILD_SHORT, i));
	}

	zassert_equal(send_indirect(CHILD_SHORT, 0), -ENOBUFS);
	zassert_equal(zzb_mlme_assoc_rsp(node, CHILD_EUI64, CHILD_SHORT, ZZB_MAC_STATUS_SUCCESS),
		      -ENOBUFS);

	k_sleep(K_MSEC(PERSISTENCE_MS + 50));
	zassert_equal(mcps_data_conf_fake.call_count, CONFIG_ZZB_MAC_INDIRECT_COUNT);
}

/* A child that was told to wait for a frame may sleep after an empty one */
ZTEST(zzb_mac_coord, test_empty_frame_ends_a_wait_for_nothing)
{
	receive(child_poll, sizeof(child_poll));
	zassert_equal(sent_count, 0);

	receive_pending(child_poll, sizeof(child_poll));
	zassert_equal(sent_count, 1);
	check_sent(0, empty_data, sizeof(empty_data));
	zassert_equal(mcps_data_conf_fake.call_count, 0);
}

ZTEST(zzb_mac_coord, test_start_selects_zigbee_frame_pending)
{
	zassert_true(radio.fpb_zigbee);
	zassert_equal(radio.idle_count, 0);
}

/* The radio lists the sleepy children that have no frame waiting */
ZTEST(zzb_mac_coord, test_radio_table_follows_the_queue)
{
	zassert_ok(zzb_mac_add_child(node, CHILD_SHORT));
	zassert_true(fpb_idle(CHILD_SHORT));

	zassert_ok(send_indirect(CHILD_SHORT, 1));
	zassert_ok(send_indirect(CHILD_SHORT, 2));
	zassert_false(fpb_idle(CHILD_SHORT));

	receive_pending(child_poll, sizeof(child_poll));
	zassert_false(fpb_idle(CHILD_SHORT), "the second frame is waiting");
	receive_pending(child_poll, sizeof(child_poll));
	zassert_true(fpb_idle(CHILD_SHORT));

	zassert_ok(send_indirect(CHILD_SHORT, 3));
	zassert_false(fpb_idle(CHILD_SHORT));
	parent.lost = 1;
	receive_pending(child_poll, sizeof(child_poll));
	zassert_false(fpb_idle(CHILD_SHORT), "the frame is back in the queue");
	k_sleep(K_MSEC(PERSISTENCE_MS + 50));
	zassert_true(fpb_idle(CHILD_SHORT), "the frame has expired");

	zzb_mac_remove_child(node, CHILD_SHORT);
	zassert_equal(radio.idle_count, 0);
}

/* The radio answers an unknown device with frame pending, so that it asks and is told to leave */
ZTEST(zzb_mac_coord, test_radio_table_holds_only_children)
{
	zassert_ok(send_indirect(OTHER_SHORT, 1));
	receive_pending(other_poll, sizeof(other_poll));

	zassert_equal(radio.idle_count, 0);
}

ZTEST(zzb_mac_coord, test_child_table)
{
	for (int i = 0; i < CONFIG_ZZB_CHILD_COUNT; i++) {
		zassert_ok(zzb_mac_add_child(node, i + 1));
	}

	zassert_ok(zzb_mac_add_child(node, 1), "already a child");
	zassert_equal(zzb_mac_add_child(node, CHILD_SHORT), -ENOMEM);

	zzb_mac_remove_child(node, 1);
	zassert_ok(zzb_mac_add_child(node, CHILD_SHORT));
	zassert_true(fpb_idle(CHILD_SHORT));
	zassert_false(fpb_idle(1));
}

/* A child added while a frame waits for it, such as one that rejoins */
ZTEST(zzb_mac_coord, test_child_added_after_its_frame)
{
	zassert_ok(send_indirect(CHILD_SHORT, 1));
	zassert_ok(zzb_mac_add_child(node, CHILD_SHORT));
	zassert_false(fpb_idle(CHILD_SHORT));

	receive_pending(child_poll, sizeof(child_poll));
	zassert_true(fpb_idle(CHILD_SHORT));
}

/* A radio without the table sets frame pending on every ACK to a data request */
ZTEST(zzb_mac_coord, test_radio_without_a_frame_pending_table)
{
	radio.no_fpb = true;
	zassert_ok(zzb_mlme_start_req(node));

	zassert_ok(zzb_mac_add_child(node, CHILD_SHORT));
	zassert_ok(send_indirect(CHILD_SHORT, 1));
	receive_pending(child_poll, sizeof(child_poll));
	receive_pending(child_poll, sizeof(child_poll));

	zassert_equal(sent_count, 2);
	check_sent(0, data, sizeof(data));
	check_sent(1, empty_data, sizeof(empty_data));
}

/* NWK keeps the timeout of a child with it, and tells an unknown device to leave */
ZTEST(zzb_mac_coord, test_data_request_is_indicated)
{
	receive(child_poll, sizeof(child_poll));
	zassert_equal(zzb_mlme_poll_ind_fake.call_count, 1);
	zassert_equal(zzb_mlme_poll_ind_fake.arg1_val, CHILD_SHORT);
	zassert_false(zzb_mlme_poll_ind_fake.arg2_val);

	zassert_ok(send_indirect(CHILD_SHORT, 1));
	receive_pending(child_poll, sizeof(child_poll));
	zassert_equal(zzb_mlme_poll_ind_fake.call_count, 2);
	zassert_true(zzb_mlme_poll_ind_fake.arg2_val);

	receive_pending(ext_poll, sizeof(ext_poll));
	zassert_equal(zzb_mlme_poll_ind_fake.call_count, 2, "a device that associates");
}

/* A router that leaves its network */
ZTEST(zzb_mac_coord, test_stop_ends_the_parent_side)
{
	zzb_mlme_set_assoc_permit(node, true);
	zassert_ok(zzb_mac_add_child(node, CHILD_SHORT));
	zassert_ok(send_indirect(CHILD_SHORT, 1));
	zassert_ok(zzb_mlme_assoc_rsp(node, CHILD_EUI64, CHILD_SHORT, ZZB_MAC_STATUS_SUCCESS));

	zzb_mac_stop_parent(node);
	zassert_equal(mcps_data_conf_fake.call_count, 1);
	zassert_equal(mcps_data_conf_fake.arg1_val, 1);
	zassert_equal(mcps_data_conf_fake.arg2_val, ZZB_MAC_STATUS_TRANSACTION_EXPIRED);
	zassert_equal(zzb_mlme_comm_status_ind_fake.call_count, 1);
	zassert_equal(radio.idle_count, 0);

	receive(beacon_req, sizeof(beacon_req));
	receive(assoc_req, sizeof(assoc_req));
	receive_pending(child_poll, sizeof(child_poll));
	zassert_equal(sent_count, 0);
	zassert_equal(zzb_mlme_assoc_ind_fake.call_count, 0);

	zassert_ok(zzb_mlme_start_req(node));
	receive(assoc_req, sizeof(assoc_req));
	zassert_equal(zzb_mlme_assoc_ind_fake.call_count, 0, "association is still permitted");
}

/* The frame in the radio when the node stops does not return to the queue */
ZTEST(zzb_mac_coord, test_stop_while_a_frame_is_in_flight)
{
	const struct zzb_mac_addr child = {
		.mode = ZZB_MAC_ADDR_SHORT,
		.pan_id = PAN_ID,
		.short_addr = CHILD_SHORT,
	};

	zassert_ok(send_indirect(CHILD_SHORT, 1));
	parent.lost = 1;
	zzb_mac_indirect_send(node, &child, true);
	zzb_mac_stop_parent(node);
	zassert_equal(mcps_data_conf_fake.call_count, 0);
	run_stack();

	zassert_equal(sent_count, 1);
	zassert_equal(mcps_data_conf_fake.call_count, 1);
	zassert_equal(mcps_data_conf_fake.arg2_val, ZZB_MAC_STATUS_TRANSACTION_EXPIRED);
}

static void before(void *fixture)
{
	mac_before(fixture);
	zzb_mlme_set_pan_id(node, PAN_ID);
	zzb_mlme_set_short_addr(node, ROUTER_SHORT);
	zassert_ok(zzb_mlme_start_req(node));
}

static void after(void *fixture)
{
	zassert_true(sys_slist_is_empty(&node->mac.parent.indirect));
	zassert_false(k_work_delayable_is_pending(&node->mac.parent.expiry));
	mac_after(fixture);
}

ZTEST_SUITE(zzb_mac_coord, NULL, mac_setup, before, after, NULL);
