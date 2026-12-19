/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* The PDCCH REG order of a 50 PRB cell on the chip (36.211 6.2.4, 6.7, 6.9, 6.8.5), as srsRAN's srsran_regs_init:
 * any PCI, PHICH resource and duration; 1 or 2 ports, normal CP, FDD. CONFIG_LTE_PHY_ANY_CELL builds only. */
#include <stdbool.h>

#include "cell_regs.h"
#include "esp_sdr/dl_decode.h"

uint16_t cell_pdcch_regs[3][CELL_REGS_MAX];
uint16_t cell_pdcch_nregs[3];
int cell_regs_pci = -1;

enum { nprb = 50, nregs = nprb * 8 };

int esp_sdr_cell_regs_build(int pci, int phich_res, bool phich_ext)
{
	static const uint8_t perm[32] = {1, 17, 9, 25, 5, 21, 13, 29, 3, 19, 11, 27, 7, 23, 15, 31,
					 0, 16, 8, 24, 4, 20, 12, 28, 2, 18, 10, 26, 6, 22, 14, 30};
	static const uint8_t groups[4] = {2, 4, 7, 13}; /* ceil(Ng * 50 / 8), Ng = 1/6, 1/2, 1, 2 */
	uint16_t reg[nregs], list[3][150];
	bool used[nregs] = {false};
	int n = 0, count[3] = {0, 0, 0};
	if (pci < 0 || pci > 503 || phich_res < 0 || phich_res > 3) return -1;
	/* Per PRB: symbol 0 has 2 REGs (6 REs, 2 CRS), symbols 1 and 2 have 3 (4 REs); lowest symbol, then k. */
	for (int prb = 0; prb < nprb; prb++) {
		static const uint8_t order[8][2] = {{0, 0}, {1, 0}, {2, 0}, {1, 1}, {2, 1}, {0, 1}, {1, 2}, {2, 2}};
		for (int i = 0; i < 8; i++) {
			const int l = order[i][0], j = order[i][1];
			reg[n++] = (uint16_t)(600 * l + 12 * prb + j * (l ? 4 : 6));
		}
	}
	/* PCFICH: 4 REGs of symbol 0 from k = 6 (PCI mod 100), a quarter of the band apart. */
	for (int i = 0; i < 4; i++) {
		const int k = (6 * (pci % (2 * nprb)) + i * 150) % 600;
		for (int r = 0; r < n; r++) used[r] |= reg[r] == k;
	}
	/* PHICH: mapping units of 3 REGs over the REGs left in symbols 0..2 (extended duration: one per symbol). */
	for (int r = 0; r < n; r++) {
		if (!used[r]) list[reg[r] / 600][count[reg[r] / 600]++] = (uint16_t)r;
	}
	for (int m = 0; m < groups[phich_res]; m++) {
		for (int i = 0; i < 3; i++) {
			const int l = phich_ext ? i : 0, nl = count[l];
			used[list[l][(pci * nl / count[0] + m + i * nl / 3) % nl]] = true;
		}
	}
	/* PDCCH per CFI: the free REGs of its symbols, through the 32-column interleaver, turned by the PCI. */
	for (int cfi = 1; cfi <= 3; cfi++) {
		uint16_t tmp[CELL_REGS_MAX];
		int m = 0;
		for (int r = 0; r < n; r++) {
			if (!used[r] && reg[r] / 600 < cfi && m < CELL_REGS_MAX) tmp[m++] = reg[r];
		}
		const int rows = (m - 1) / 32 + 1, dummy = 32 * rows - m;
		int k = 0;
		for (int j = 0; j < 32; j++) {
			for (int i = 0; i < rows; i++) {
				const int at = i * 32 + perm[j];
				if (at < dummy) continue;
				const int kp = k < pci ? (m + k - pci % m) % m : (k - pci) % m;
				cell_pdcch_regs[cfi - 1][at - dummy] = tmp[kp];
				k++;
			}
		}
		cell_pdcch_nregs[cfi - 1] = (uint16_t)(m / 9 * 9);
	}
	cell_regs_pci = pci;
	return 0;
}
