/* SPDX-License-Identifier: Apache-2.0 */

/* The application of the build test defines the device; its main() is not called */
#define main build_test_main
#include "../../build/radio/src/main.c"
#undef main

#include "fuzz.h"

const struct zzb_device *const fuzz_device = &device;
