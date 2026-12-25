/* SPDX-License-Identifier: Apache-2.0 */

/*
 * AddressSanitizer does not see a read behind a frame, which stays inside its buffer. The linker
 * passes the calls of the parsers here (--wrap), and the bytes behind the frame are poisoned
 * during the call.
 */

#include <sanitizer/asan_interface.h>
#include <zephyr/net_buf.h>

#include "aps/aps.h"
#include "aps/frame.h"
#include "mac/frame.h"
#include "nwk/frame.h"
#include "sec/aux_hdr.h"

/* More than the longest field */
#define TAIL_LEN 24

#define WRAP_PARSER(_name, _type)                                                                  \
	int __real_##_name(const uint8_t *p, size_t len, _type *out);                              \
	int __wrap_##_name(const uint8_t *p, size_t len, _type *out);                              \
	int __wrap_##_name(const uint8_t *p, size_t len, _type *out)                               \
	{                                                                                          \
		int ret;                                                                           \
                                                                                                   \
		ASAN_POISON_MEMORY_REGION(p + len, TAIL_LEN);                                      \
		ret = __real_##_name(p, len, out);                                                 \
		ASAN_UNPOISON_MEMORY_REGION(p + len, TAIL_LEN);                                    \
		return ret;                                                                        \
	}

WRAP_PARSER(zzb_mac_beacon_parse, uint16_t)
WRAP_PARSER(zzb_mac_cmd_parse, struct zzb_mac_cmd)
WRAP_PARSER(zzb_nwk_hdr_parse, struct zzb_nwk_hdr)
WRAP_PARSER(zzb_nwk_cmd_parse, struct zzb_nwk_cmd)
WRAP_PARSER(zzb_nwk_beacon_parse, struct zzb_nwk_beacon)
WRAP_PARSER(zzb_sec_aux_hdr_parse, struct zzb_sec_aux_hdr)
WRAP_PARSER(zzb_aps_hdr_parse, struct zzb_aps_hdr)
WRAP_PARSER(zzb_aps_cmd_parse, struct zzb_aps_cmd)

void __real_zzb_apsde_data_ind(struct zzb_node *node, struct net_buf *buf,
			       const struct zzb_apsde_ind *ind);
void __wrap_zzb_apsde_data_ind(struct zzb_node *node, struct net_buf *buf,
			       const struct zzb_apsde_ind *ind);

/* ZDO and ZCL parse the ASDU in place; the reference keeps the buffer from a response */
void __wrap_zzb_apsde_data_ind(struct zzb_node *node, struct net_buf *buf,
			       const struct zzb_apsde_ind *ind)
{
	uint8_t *tail = net_buf_tail(buf);
	size_t len = net_buf_tailroom(buf);

	(void)net_buf_ref(buf);
	ASAN_POISON_MEMORY_REGION(tail, len);
	__real_zzb_apsde_data_ind(node, buf, ind);
	ASAN_UNPOISON_MEMORY_REGION(tail, len);
	net_buf_unref(buf);
}
