// SPDX-License-Identifier: GPL-2.0+
/*
 * Keytable for the Magcubic HY320F projector's stock IR remote: NEC,
 * address 0x02 (scancodes recorded with ir-keytable -t, 2026-11-10).
 * Built in and named by the DT (linux,rc-map-name), so the input device
 * carries these keys from the start: a keymap loaded later from userspace
 * is not seen by a compositor that already opened the device.
 */

#include <media/rc-map.h>
#include <linux/module.h>

static struct rc_map_table hy320f[] = {
	{ 0x209, KEY_UP },
	{ 0x201, KEY_DOWN },
	{ 0x20a, KEY_LEFT },
	{ 0x208, KEY_RIGHT },
	{ 0x20b, KEY_ENTER },
	{ 0x21f, KEY_ESC },		/* Back: Plasma Bigscreen navigates back on Escape, ignores KEY_BACK */
	{ 0x20d, KEY_HOMEPAGE },
	{ 0x21e, KEY_MENU },
	{ 0x215, KEY_VOLUMEUP },
	{ 0x211, KEY_VOLUMEDOWN },
	{ 0x202, KEY_MUTE },
	{ 0x21d, KEY_POWER },
	{ 0x266, KEY_VOICECOMMAND },
	{ 0x250, KEY_PROG1 },		/* focus - */
	{ 0x251, KEY_PROG2 },		/* focus + */
};

static struct rc_map_list hy320f_map = {
	.map = {
		.scan		= hy320f,
		.size		= ARRAY_SIZE(hy320f),
		.rc_proto	= RC_PROTO_NEC,
		.name		= "rc-hy320f",
	}
};

static int __init init_rc_map_hy320f(void)
{
	return rc_map_register(&hy320f_map);
}

static void __exit exit_rc_map_hy320f(void)
{
	rc_map_unregister(&hy320f_map);
}

module_init(init_rc_map_hy320f)
module_exit(exit_rc_map_hy320f)

MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Magcubic HY320F IR remote keytable");
