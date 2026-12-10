/* SPDX-License-Identifier: GPL-2.0 WITH Linux-syscall-note */
/*
 * UAPI for the Allwinner H726 KSC (Keystone Correction) driver.
 */
#ifndef _UAPI_LINUX_H726_KSC_H
#define _UAPI_LINUX_H726_KSC_H

#include <linux/ioctl.h>
#include <linux/types.h>

#define H726_KSC_PAGE_SIZE	4096U
#define H726_KSC_LUT_MAX_SIZE	(256U * 1024U)

struct h726_ksc_apply {
	__u32 enable;		/* 0 = pass-through, 1 = warp enabled */
	__u32 stride;		/* grid row stride in entries ([11:0]) */
	__u32 x0;		/* grid first panel column */
	__u32 x1;		/* grid last panel column (inclusive) */
	__u32 y0;		/* grid first panel row */
	__u32 y1;		/* grid last panel row (inclusive) */
	__u32 filter_offset;	/* byte offset of filter page inside LUT */
	__u32 lut_size;		/* total bytes in LUT image (grid + filter + tail) */
	__u64 lut_ptr;		/* userspace pointer to LUT image (ignored if !enable) */
};

#define H726_KSC_IOC_MAGIC	'K'
#define H726_KSC_IOC_APPLY	_IOW(H726_KSC_IOC_MAGIC, 1, struct h726_ksc_apply)

#endif /* _UAPI_LINUX_H726_KSC_H */
