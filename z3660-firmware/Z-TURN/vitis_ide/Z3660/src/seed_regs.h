#ifndef SEED_REGS_H
#define SEED_REGS_H

/* ---------------------------------------------------------------------------
 * Register seeds REG_ZZ_* and the timing table (cd[]).
 *
 * PORTABLE: builds in the firmware (ARM32), in fs-uae (ARM64) and on the host.
 * Does NOT include xclk_wiz.h nor touch the PLL: only DATA (cd[]) and the
 * register writes. So the Amiga ZTop sees the values in use (SCSI/ADF/Timings/Info)
 * both on real hardware and in the emulator.
 *
 * They used to live in config_clk.c, which depends on the Xilinx PLL (XClk_Wiz) and so
 * fs-uae could not compile it: it did not seed the registers and the ZTop
 * showed all units as "Disabled" and the timings at 0.
 * ------------------------------------------------------------------------- */

/* --- Timing table (pure data) --- */
typedef struct {
   int divider;
   int phase;
   int dutycycle;
} clock_st;

typedef struct {
   int clk;
   int M;
   int D;
   clock_st axi;
   clock_st pclk;
   clock_st clken;
   clock_st bclk;
   clock_st cpuclk;
   clock_st clk90;
   int emu_extra_phase;
} clock_data;

#define TIMING_CD_NUM 15   /* cd[] entries from 50..120 MHz */

extern clock_data cd[];

/* --- Seeds --- */
/* Seed REG_ZZ_TIMING_* from cd[index] so the Amiga ZTop shows the
 * timing in use (the firmware is the one that owns cd[]). */
void seed_timing_registers(int index);
/* Seed REG_ZZ_SCSI_SEL_0.. / REG_ZZ_ADF_SEL_0.. from config (display
 * index, config + 1) so the Amiga's SCSI/ADF tabs read their mapping. */
void seed_sel_registers(void);
/* Seed the Info tab registers (arm_freq/bootscreen_res/doubled_cursor). */
void seed_info_registers(void);

/* Index in cd[] of the requested (MHz) frequency. */
unsigned int get_clock_index(int clk);

/* Trim '=', tabs and trailing newlines (pure; used by read_timings and
 * write_timings_ext). */
void trim_equal(char *str);

/* Read timings/<profile>.txt and fill cd[]. PORTABLE (FatFs + cd[]): called
 * by the firmware in main.c and by fs-uae at startup. */
int read_timings(void);

/* --- Timings persistence to the SD (timings/<profile>.txt) ---
 * PORTABLE: uses each platform's FatFs (firmware, fs-uae, host). The
 * message "Writing ..." is delegated to an optional callback to avoid depending on
 * print_hdmi_ln (which only exists in the firmware). Returns 1 if it wrote.
 * revision_major/minor/beta/alfa: the firmware's REVISION_*; pass 0 if not
 * applicable (so it does not depend on version.h or alfa.txt). */
int write_timings_ext(int revision_major, int revision_minor,
                      int revision_beta, int revision_alfa,
                      void (*print_cb)(const char *msg));

#endif /* SEED_REGS_H */
