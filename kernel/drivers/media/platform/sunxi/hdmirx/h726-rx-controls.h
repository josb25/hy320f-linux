/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Unconnected receiver controls. Preserves native byte access order only.
 * Bank ownership is a caller precondition; clock/reset, IRQ and firmware
 * ownership and all hardware settling behavior still need implementation.
 */
#ifndef H726_RX_CONTROLS_H
#define H726_RX_CONTROLS_H
#include "h726-rx-setup.h"
#include "h726-rx-controls-data.h"

static inline int h726_rx_apply_control(const struct h726_rx_setup_io *io,
					enum h726_rx_control command,
					unsigned int argument)
{
	unsigned int i;

	if ((unsigned int)command >= H726_RX_CONTROL_COUNT || argument > 2)
		return -EINVAL;
	for (i = 0; i < ARRAY_SIZE(h726_rx_controls); i++) {
		const struct h726_rx_control_table *table = &h726_rx_controls[i];

		if (table->command == command && table->argument == argument)
			return h726_rx_apply_ops(io, table->ops, table->count);
	}
	return -EINVAL;
}

#endif
