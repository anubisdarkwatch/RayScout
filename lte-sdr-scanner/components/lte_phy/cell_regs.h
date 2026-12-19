/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* The PDCCH REG tables of a CONFIG_LTE_PHY_ANY_CELL build, made at run time (cell_regs.c) in pdcch_regs.h's layout:
 * per CFI the REGs in PDCCH order, each 600 * OFDM symbol + its first RE (50 PRB, 1 or 2 ports, normal CP). */
#ifndef CELL_REGS_H_
#define CELL_REGS_H_
#include <stdint.h>

#define CELL_REGS_MAX 390	/* CFI 3, PHICH Ng 1/6 */
#define CELL_DCI_1A_BITS 27	/* 50 PRB, FDD */
#define CELL_PHICH_REGS {{0}}	/* PHICH is not read in these builds */
extern uint16_t cell_pdcch_regs[3][CELL_REGS_MAX];
extern uint16_t cell_pdcch_nregs[3];
extern int cell_regs_pci;	/* the PCI the tables are for, -1 before the first build */
#define CELL_TAB_PCI cell_regs_pci
#endif
