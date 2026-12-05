#ifndef CONFIG_CLK_H
#define CONFIG_CLK_H

#include "xclk_wiz.h"

/* cd[], clock_data/clock_st and the 3 register seeds now live in
 * seed_regs.{c,h} (PORTABLE: they do not depend on the PLL and fs-uae/host
 * compile them too). Included here to not break anyone who included it. */
#include "seed_regs.h"

void configure_clk(int clk, int verbose, int nbr);
unsigned int get_clock_index(int clk);
extern int write_timings(void);

#endif // CONFIG_CLK_H
