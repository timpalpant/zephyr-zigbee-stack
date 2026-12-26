/* SPDX-License-Identifier: Apache-2.0 */

#ifndef ZZB_TESTS_COMMON_FAKE_RADIO_H_
#define ZZB_TESTS_COMMON_FAKE_RADIO_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <zephyr/device.h>

/* A test with more radios sets it in its CMakeLists.txt */
#ifndef FAKE_RADIO_COUNT
#define FAKE_RADIO_COUNT 2
#endif

/*
 * Radio devices for the custom-L2 backend, connected by an in-process medium. A frame reaches the
 * radios on the channel of its sender whose receiver is on. stop() turns the receiver off and
 * start() on, and a TX leaves it on only with RxOnWhenIdle TRUE.
 */
extern const struct device *const fake_radios[FAKE_RADIO_COUNT];

/*
 * Restores all links without loss, the interfaces, the filters (PAN ID 0xffff, short address 0xfffe, IEEE
 * address 0) and the receivers: on, with RxOnWhenIdle TRUE
 */
void fake_radio_reset(void);

/* Loses percent of the frames and of the ACKs, each receiver on its own; 0 after a reset */
void fake_radio_set_loss(int percent);

/* Sets the RSSI of the frames of radio "from" at radio "to"; -60 dBm after a reset */
void fake_radio_set_rssi(int from, int to, int8_t dbm);

/* Sets whether radio "to" receives the frames of radio "from" */
void fake_radio_set_link(int from, int to, bool up);

/* Receives a frame that a radio accepts and returns the frame pending bit of its ACK */
typedef bool (*fake_radio_rx_cb)(const uint8_t *frame, size_t len);

/* Passes the frames that radio accepts to cb instead of its interface; NULL restores it */
void fake_radio_set_rx_cb(int radio, fake_radio_rx_cb cb);

/* Sends frame from radio "from" to the radios on its channel that accept it, without an ACK */
void fake_radio_send(int from, const uint8_t *frame, size_t len);

/* Returns whether the receiver of radio is on */
bool fake_radio_rx_on(int radio);

#endif /* ZZB_TESTS_COMMON_FAKE_RADIO_H_ */
