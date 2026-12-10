/* SPDX-License-Identifier: GPL-2.0 WITH Linux-syscall-note */
#ifndef _UAPI_H726_HDMI_MCU_H
#define _UAPI_H726_HDMI_MCU_H
#include <linux/ioctl.h>
#include <linux/types.h>

/* Legacy stock callback frame layout, fixed across 32/64-bit callers.
 * Device is /dev/h726-hdmi-mcu, not the vendor's general-purpose mcu_comm.
 * Send is opt-in and accepts only strictly sized HDMI commands.
 */
struct h726_hdmi_mcu_frame {
	__le32 length;
	__u8 payload[128];
};

struct h726_hdmi_mcu_stats {
	__aligned_u64 rx_frames;
	__aligned_u64 rx_dropped;
	__aligned_u64 rx_bad;
	__aligned_u64 rx_expired;
	__aligned_u64 tx_frames;
	__aligned_u64 tx_errors;
	__u32 flags;
	__u32 reserved;
};

/* Cached complete wire messages, oldest first. Reading does not drain the
 * user queue, read hardware, transmit or reset anything. */
#define H726_MCU_RECENT_COUNT 16
struct h726_hdmi_mcu_record {
	__u8 sequence, type, length, reserved;
	__u8 payload[128];
};
struct h726_hdmi_mcu_recent {
	__u32 count, overwritten;
	struct h726_hdmi_mcu_record records[H726_MCU_RECENT_COUNT];
};

#define H726_MCU_DEAD		(1U << 0)
#define H726_MCU_TX_ALLOWED	(1U << 1)
#define H726_MCU_CONTROL_ALLOWED	(1U << 2)
#define H726_MCU_TX_POISONED	(1U << 3)
#define H726_MCU_RX_FAULT	(1U << 4)

#define H726_HDMI_MCU_SEND _IOWR('_', 1, struct h726_hdmi_mcu_frame)
#define H726_HDMI_MCU_STATS _IOR('_', 2, struct h726_hdmi_mcu_stats)
#define H726_HDMI_MCU_RECENT _IOR('_', 3, struct h726_hdmi_mcu_recent)
#endif
