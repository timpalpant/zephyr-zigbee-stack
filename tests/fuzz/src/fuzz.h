/* SPDX-License-Identifier: Apache-2.0 */

#ifndef ZZB_TESTS_FUZZ_FUZZ_H_
#define ZZB_TESTS_FUZZ_FUZZ_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <zephyr/device.h>
#include <zzb/zzb.h>

/* The device of tests/build/radio, which has every cluster of the stack */
extern const struct zzb_device *const fuzz_device;

/* A radio that acknowledges every frame and receives what the harness passes to it */
extern const struct device *const fuzz_radio;

/* Bits of the behavior of the radio */
#define FUZZ_RADIO_NO_ACK  BIT(0)
#define FUZZ_RADIO_BUSY    BIT(1)
#define FUZZ_RADIO_PENDING BIT(2)

/* RSSI of the frames after a reset, in dBm */
#define FUZZ_RADIO_RSSI (-60)

/* Sets the behavior and drops the armed frames */
void fuzz_radio_reset(void);
void fuzz_radio_set(uint8_t behavior);
void fuzz_radio_set_rssi(int8_t dbm);

/* Passes a frame to the stack */
void fuzz_radio_rx(const uint8_t *frame, size_t len);

/* Passes a frame to the stack at its next acknowledged transmission; one frame per transmission */
void fuzz_radio_arm(const uint8_t *frame, size_t len);

#endif /* ZZB_TESTS_FUZZ_FUZZ_H_ */
