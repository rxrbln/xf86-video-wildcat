/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Wildcat Realizm pixel PLL.
 *
 *	Fout = M * Fref / (N * 2^P)
 *
 * packed as { ctrl[7:0], N[15:8], M[23:16], P[26:24] }.  The divider ranges and
 * the VCO/PFD limits below are the ones the vendor's own solver enforces.
 *
 * Copyright 2026 René Rebe <rene@exactco.de>
 */

#include "wildcat.h"

/*
 * Exhaustive search over (M, N, P) for the closest achievable output.  The
 * space is small enough that there is no reason to be clever, and being exact
 * matters more than being fast on a once-per-modeset path.
 *
 * Only the internal reference is searched: the vendor's clock-source selector
 * returns refSel 0 for the video path unconditionally, and the external 54 MHz
 * reference is a genlock input rather than a second choice.
 */
Bool
WildcatPLLSolve(uint32_t target_khz, WildcatPLLSetting *out)
{
	uint32_t ref = WC_PLL_REF_INTERNAL_KHZ;
	uint32_t best_err = 0xffffffff;
	uint32_t n;

	if (!target_khz)
		return FALSE;

	out->out_khz = 0;

	for (n = WC_PLL_N_MIN; n <= WC_PLL_N_MAX; n++) {
		uint32_t pfd = ref / n;
		uint32_t m;

		if (pfd < WC_PLL_PFD_MIN_KHZ || pfd > WC_PLL_PFD_MAX_KHZ)
			continue;

		for (m = WC_PLL_M_MIN; m <= WC_PLL_M_MAX; m++) {
			uint32_t vco = (uint32_t)((uint64_t)ref * m / n);
			uint32_t p;

			if (vco < WC_PLL_VCO_MIN_KHZ || vco > WC_PLL_VCO_MAX_KHZ)
				continue;

			for (p = 0; p <= WC_PLL_P_MAX; p++) {
				uint32_t fout = vco >> p;
				uint32_t err = fout > target_khz ?
					fout - target_khz : target_khz - fout;

				if (err >= best_err)
					continue;

				best_err = err;
				out->m = m;
				out->n = n;
				out->p = p;
				out->refsel = WC_PLL_REFSEL_INTERNAL;
				out->out_khz = fout;
			}
		}
	}

	return out->out_khz != 0;
}

/*
 * The M field is 8 bits and 128 is the top of the legal range, so 128 is
 * encoded as 0.  Getting this wrong programs a wildly wrong multiplier.
 */
uint32_t
WildcatPLLEncode(const WildcatPLLSetting *s)
{
	uint32_t m = (s->m == WC_PLL_M_MAX) ? 0 : s->m;

	return ((s->n & 0xff) << 8) |
	       ((m & 0xff) << 16) |
	       ((s->p & 0x7) << 24);
}
