/* SPDX-License-Identifier: Apache-2.0 */

#include <errno.h>
#include <zephyr/kernel.h>
#include <zephyr/ztest.h>
#include <zzb/bdb.h>

#include "bdb/bdb.h"
#include "common/node.h"
#include "fakes.h"
#include "mac/mac.h"
#include "nwk/nwk.h"
#include "zdo/zdo.h"

/* nwkCapabilityInformation: device type, allocate address, receiver on when idle, mains power */
#define ROUTER_CAPABILITY 0x8e

static struct zzb_node *router;

static const struct zzb_nwk_network network = {.ext_pan_id = EXT_PAN_ID, .permit_join = true};

static void *setup(void)
{
	router = test_node();
	return NULL;
}

static void before(void *fixture)
{
	reset_fakes();
	router->router = true;
	reboot(true);
}

static void after(void *fixture)
{
	router->router = false;
}

static void check_event(enum zzb_bdb_event event, enum zzb_bdb_status status)
{
	zassert_equal(events.count, 1);
	zassert_equal(events.event, event);
	zassert_equal(events.status, status);
}

/* BDB 7.1 step 3: only an end device rejoins */
ZTEST(zzb_bdb_router, test_start_on_a_network_resumes)
{
	zassert_ok(zzb_bdb_start(router));
	run_stack();
	zassert_equal(zzb_nlme_start_router_req_fake.call_count, 1);
	zassert_equal(zzb_zdo_parent_annce_start_fake.call_count, 1);
	zassert_equal(zzb_nlme_join_req_fake.call_count, 0);
	zassert_equal(zzb_zdo_device_annce_req_fake.call_count, 0);
	check_event(ZZB_BDB_EVENT_INIT, ZZB_BDB_SUCCESS);
}

ZTEST(zzb_bdb_router, test_start_off_a_network)
{
	reboot(false);
	zassert_ok(zzb_bdb_start(router));
	run_stack();
	zassert_equal(zzb_nlme_start_router_req_fake.call_count, 0);
	zassert_equal(zzb_zdo_parent_annce_start_fake.call_count, 0);
	check_event(ZZB_BDB_EVENT_INIT, ZZB_BDB_NOT_ON_A_NETWORK);
}

/* A router that cannot resume rejoins, and starts after it */
ZTEST(zzb_bdb_router, test_failed_resume_rejoins)
{
	zzb_nlme_start_router_req_fake.return_val = -EINVAL;
	zassert_ok(zzb_bdb_start(router));
	run_stack();
	zassert_equal(events.count, 0);
	zassert_equal(zzb_nlme_join_req_fake.call_count, 1);
	zassert_equal(zzb_nlme_join_req_fake.arg5_val, ROUTER_CAPABILITY);
	zassert_true(zzb_nlme_join_req_fake.arg6_val);

	zzb_nlme_start_router_req_fake.return_val = 0;
	zzb_nlme_join_conf(router, ZZB_NWK_STATUS_SUCCESS);
	zassert_equal(zzb_nlme_start_router_req_fake.call_count, 2);
	zassert_equal(zzb_zdo_device_annce_req_fake.call_count, 1);
	zassert_equal(zzb_zdo_parent_annce_start_fake.call_count, 0);
	check_event(ZZB_BDB_EVENT_INIT, ZZB_BDB_SUCCESS);
}

/* BDB 8.2 steps 11 to 16 */
ZTEST(zzb_bdb_router, test_steering_starts_the_router)
{
	reboot(false);
	zassert_ok(zzb_bdb_steering(router));
	zzb_nlme_network_discovery_conf(router, ZZB_MAC_STATUS_SUCCESS, &network, 1);
	zassert_equal(zzb_nlme_join_req_fake.arg5_val, ROUTER_CAPABILITY);
	zzb_nlme_join_conf(router, ZZB_MAC_STATUS_SUCCESS);
	zassert_equal(zzb_nlme_start_router_req_fake.call_count, 0);

	zzb_bdb_nwk_key_ind(router);
	zassert_equal(zzb_nlme_start_router_req_fake.call_count, 1);
	zassert_equal(zzb_zdo_device_annce_req_fake.call_count, 1);
	zassert_equal(zzb_zdo_parent_annce_start_fake.call_count, 0);
	zassert_equal(zzb_nlme_permit_joining_req_fake.call_count, 0);

	zzb_zdo_node_desc_conf(router, ZZB_ZDP_SUCCESS, 0x0000, 0x0000);
	zassert_equal(zzb_zdo_mgmt_permit_joining_req_fake.call_count, 1);
	zassert_equal(zzb_nlme_permit_joining_req_fake.call_count, 1);
	zassert_equal(zzb_nlme_permit_joining_req_fake.arg1_val, 180);
	check_event(ZZB_BDB_EVENT_STEERING, ZZB_BDB_SUCCESS);
}

/* BDB 8.1 step 4 */
ZTEST(zzb_bdb_router, test_steering_on_a_network_opens_the_router)
{
	zassert_ok(zzb_bdb_steering(router));
	zassert_equal(zzb_zdo_mgmt_permit_joining_req_fake.call_count, 1);
	zassert_equal(zzb_nlme_permit_joining_req_fake.call_count, 1);
	zassert_equal(zzb_nlme_permit_joining_req_fake.arg1_val, 180);
	check_event(ZZB_BDB_EVENT_STEERING, ZZB_BDB_SUCCESS);
}

ZTEST_SUITE(zzb_bdb_router, NULL, setup, before, after, NULL);
