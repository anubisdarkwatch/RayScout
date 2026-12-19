/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* The board's crystal correction (parts per billion) in NVS (namespace "board", key "xtal_ppb"). Flash writes stall
 * the CPU: store and clear only while the radio is idle. */
#ifndef BOARD_XTAL_H_
#define BOARD_XTAL_H_
#include <stdint.h>

/* 0 and *ppb, or -1 (nothing stored; *ppb unchanged). */
int board_xtal_load(int32_t *ppb);
int board_xtal_store(int32_t ppb);	/* 0 or -1 */
int board_xtal_clear(void);		/* 0 or -1 */
#endif
