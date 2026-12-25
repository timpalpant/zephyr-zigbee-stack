/* SPDX-License-Identifier: Apache-2.0 */

#include <zephyr/settings/settings.h>

/* Every input starts from the same state, so the records are dropped */
static int load(struct settings_store *cs, const struct settings_load_arg *arg)
{
	return 0;
}

static int save(struct settings_store *cs, const char *name, const char *value, size_t val_len)
{
	return 0;
}

static const struct settings_store_itf itf = {
	.csi_load = load,
	.csi_save = save,
};

static struct settings_store store = {
	.cs_itf = &itf,
};

int settings_backend_init(void)
{
	settings_src_register(&store);
	settings_dst_register(&store);
	return 0;
}
