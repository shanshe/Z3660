#include "xil_io.h"
#include "ps7_init_simple.h"
#include <stdio.h>

uint32_t get_current_cpu_frequency();

// Macros exactly as in Xilinx FSBL
#define EMIT_WRITE(addr, val) do { \
    Xil_Out32((addr), (val)); \
    __asm__ volatile ("dsb st"); \
    __asm__ volatile ("isb sy"); \
} while (0)

#define EMIT_MASKWRITE(addr, mask, val) do { \
    uint32_t reg_val = Xil_In32(addr); \
    reg_val = (reg_val & (~(mask))) | (val); \
    Xil_Out32((addr), reg_val); \
    __asm__ volatile ("dsb st"); \
    __asm__ volatile ("isb sy"); \
} while (0)

#define EMIT_MASKPOLL(addr, mask) do { \
    int timeout = 1000000; \
    int locked = 0; \
    for(volatile int i = 0; i < timeout; i++) { \
        if (Xil_In32(addr) & (mask)) { \
            locked = 1; \
            break; \
        } \
    } \
    if (!locked) { \
        printf("ERROR: Timeout waiting for mask 0x%08X at 0x%08X\n", (unsigned int)(mask), (unsigned int)(addr)); \
        return -1; \
    } \
} while (0)

/**
 * @brief Implementation based exactly on Xilinx FSBL
 * Configures ARM PLL for different frequencies according to freq_code
 * @param freq_code 0=667MHz, 1=767MHz, 2=867MHz, 3=900MHz, 4=933MHz, 5=967MHz, 6=1000MHz,
 *                  7=1033MHz, 8=1067MHz, 9=1100MHz, 10=1133MHz, 11=1167MHz, 12=1200MHz,
 *                  13=1233MHz, 14=1267MHz, 15=1300MHz
 */
int ps7_init_custom(int freq_code) {
//#define DEBUG_PS7_INIT_CUSTOM

    uint32_t pll_params, pll_ctrl_val;
#ifdef DEBUG_PS7_INIT_CUSTOM
    uint32_t target_fbdiv;
    const char *freq_name;
#endif
    printf("Current CPU Frequency: %3.3f MHz\n",get_current_cpu_frequency()/1000000.0f);

    // ARM PLL configuration table: index = freq_code (0..13)
    static const struct {
        uint32_t pll_params;   // LOCK_CNT, PLL_CP, PLL_RES
        uint32_t pll_ctrl_val; // FBDIV
        uint32_t target_fbdiv;
        const char *freq_name;
    } pll_table[] = {
        {0x000FA220U, 0x00028000U, 40,  "667 MHz"},  //  667 MHz (FBDIV=40, Divisor=2)  LOCK_CNT=0xFA, PLL_CP=0x2, PLL_RES=0x2
        {0x000FA260U, 0x0002E000U, 46,  "767 MHz"},  //  767 MHz (FBDIV=46, Divisor=2)  LOCK_CNT=0xFA, PLL_CP=0x2, PLL_RES=0x6
        {0x000FA240U, 0x00034000U, 52,  "867 MHz"},  //  867 MHz (FBDIV=52, Divisor=2)  LOCK_CNT=0xFA, PLL_CP=0x2, PLL_RES=0x4
        {0x000FA240U, 0x00036000U, 54,  "900 MHz"},  //  900 MHz (FBDIV=54, Divisor=2)  LOCK_CNT=0xFA, PLL_CP=0x2, PLL_RES=0x4
        {0x000FA220U, 0x00038000U, 56,  "933 MHz"},  //  933 MHz (FBDIV=56, Divisor=2)  LOCK_CNT=0xFA, PLL_CP=0x2, PLL_RES=0x2
        {0x000FA260U, 0x0003A000U, 58,  "967 MHz"},  //  967 MHz (FBDIV=58, Divisor=2)  LOCK_CNT=0xFA, PLL_CP=0x2, PLL_RES=0x6
        {0x000FA260U, 0x0003C000U, 60, "1000 MHz"},  // 1000 MHz (FBDIV=60, Divisor=2)  LOCK_CNT=0xFA, PLL_CP=0x2, PLL_RES=0x6
        {0x000FA260U, 0x0003E000U, 62, "1033 MHz"},  // 1033 MHz (FBDIV=62, Divisor=2)  LOCK_CNT=0xFA, PLL_CP=0x2, PLL_RES=0x6
        {0x000FA260U, 0x00040000U, 64, "1067 MHz"},  // 1067 MHz (FBDIV=64, Divisor=2)  LOCK_CNT=0xFA, PLL_CP=0x2, PLL_RES=0x6
        {0x000FA260U, 0x00042000U, 66, "1100 MHz"},  // 1100 MHz (FBDIV=66, Divisor=2)  LOCK_CNT=0xFA, PLL_CP=0x2, PLL_RES=0x6
        {0x000FA260U, 0x00044000U, 68, "1133 MHz"},  // 1133 MHz (FBDIV=68, Divisor=2)  LOCK_CNT=0xFA, PLL_CP=0x2, PLL_RES=0x6
        {0x000FA260U, 0x00046000U, 70, "1167 MHz"},  // 1167 MHz (FBDIV=70, Divisor=2)  LOCK_CNT=0xFA, PLL_CP=0x2, PLL_RES=0x6
        {0x000FA260U, 0x00048000U, 72, "1200 MHz"},  // 1200 MHz (FBDIV=72, Divisor=2)  LOCK_CNT=0xFA, PLL_CP=0x2, PLL_RES=0x6
        {0x000FA260U, 0x0004A000U, 74, "1233 MHz"},  // 1233 MHz (FBDIV=74, Divisor=2)  LOCK_CNT=0xFA, PLL_CP=0x2, PLL_RES=0x6
    };

    // Verify valid range (0..13)
    if (freq_code < 0 || freq_code >= 14) {
        printf("[Core0] Invalid frequency code: %d\n", freq_code);
        return -1;
    }

    pll_params = pll_table[freq_code].pll_params;
    pll_ctrl_val = pll_table[freq_code].pll_ctrl_val;
#ifdef DEBUG_PS7_INIT_CUSTOM
    target_fbdiv = pll_table[freq_code].target_fbdiv;
    freq_name = pll_table[freq_code].freq_name;
#endif
    
#ifdef DEBUG_PS7_INIT_CUSTOM
    printf("ps7_init_custom: Configuring ARM PLL for %s (FBDIV=%lu)...\n", freq_name, target_fbdiv);
#endif
    // 1. UNLOCK SLCR (same as FSBL)
    EMIT_WRITE(0XF8000008, 0x0000DF0DU);
#ifdef DEBUG_PS7_INIT_CUSTOM
    printf("SLCR unlocked\n");
#endif
    // 2. Configure PLL parameters
    EMIT_MASKWRITE(0XF8000110, 0x003FFFF0U, pll_params);
#ifdef DEBUG_PS7_INIT_CUSTOM
    printf("PLL parameters configured\n");
#endif
    // 3. Configure FBDIV
    EMIT_MASKWRITE(0XF8000100, 0x0007F000U, pll_ctrl_val);
#ifdef DEBUG_PS7_INIT_CUSTOM
    printf("FBDIV=%lu configured for %s\n", target_fbdiv, freq_name);
#endif
    // 4. Put PLL in bypass
    EMIT_MASKWRITE(0XF8000100, 0x00000010U, 0x00000010U);
#ifdef DEBUG_PS7_INIT_CUSTOM
    printf("PLL in bypass\n");
#endif    
    // 5. Reset PLL  
    EMIT_MASKWRITE(0XF8000100, 0x00000001U, 0x00000001U);
#ifdef DEBUG_PS7_INIT_CUSTOM
    printf("PLL reset activated\n");
#endif
    // 6. Remove PLL reset
    EMIT_MASKWRITE(0XF8000100, 0x00000001U, 0x00000000U);
#ifdef DEBUG_PS7_INIT_CUSTOM
    printf("PLL reset deactivated\n");
#endif
    // 7. Wait for PLL to lock
    EMIT_MASKPOLL(0XF800010C, 0x00000001U);
#ifdef DEBUG_PS7_INIT_CUSTOM
    printf("PLL locked\n");
#endif
    // 8. Remove PLL bypass
    EMIT_MASKWRITE(0XF8000100, 0x00000010U, 0x00000000U);
#ifdef DEBUG_PS7_INIT_CUSTOM
    printf("PLL bypass removed\n");
#endif
    // 9. Configure clock divisor (Divisor=2)
    EMIT_MASKWRITE(0XF8000120, 0x1F003F30U, 0x1F000200U);
#ifdef DEBUG_PS7_INIT_CUSTOM
    printf("Divisor=2 configured\n");
    
    printf("ps7_init_custom: ARM PLL successfully configured for %s\n", freq_name);
#endif
    ps7_ddr_get_frequency(0);

    return 0;
}

// Original function for compatibility
int ps7_init() {
    return ps7_init_custom(0); // Default 667 MHz
}



/**
 * @brief Reads current DDR PLL frequency configuration
 * @param debug Set to 1 to print debug information, 0 for silent
 * @return DDR frequency in MHz, or 0 if unable to read
 */
int ps7_ddr_get_frequency(int debug) {
    // Read the DDR PLL configuration register (0xF8000104)
    uint32_t ddr_pll_ctrl = Xil_In32(0xF8000104);
    
    // Extract the FBDIV value (bits [18:12])
    uint32_t fbdiv = (ddr_pll_ctrl >> 12) & 0x7F;
        
    // Check whether the PLL is in bypass
    uint32_t bypass = (ddr_pll_ctrl >> 4) & 0x1;
    uint32_t reset = ddr_pll_ctrl & 0x1;

    uint32_t ddr_divisors = Xil_In32(0xF8000124);
    uint32_t ddr3x_divisor = (ddr_divisors >> 20) & 0x7;
/*    
    // Read DDR divisors register (0xF8000124)
    uint32_t ddr2x_divisor = (ddr_divisors >> 26) & 0x7;
    if (debug) {
        printf("DDR PLL Debug:\n");
        printf("  FBDIV=0x%lx (%lu)\n", fbdiv, fbdiv);
        printf("  DDR3X_DIV=0x%lx, DDR2X_DIV=0x%lx\n", ddr3x_divisor, ddr2x_divisor);
        printf("  BYPASS=%lu, RESET=%lu\n", bypass, reset);
        printf("  PLL_CTRL register: 0x%08lx\n", ddr_pll_ctrl);
        printf("  DIVISORS register: 0x%08lx\n", ddr_divisors);
    }
*/
    // If the PLL is in bypass or reset, the frequency is not valid
    if (bypass || reset) {
        if (debug) printf("  DDR PLL not configured properly (bypass or reset)\n");
        return 0;
    }
    
    // Calculate base PLL frequency (FBDIV * 33.333MHz)
    uint32_t pll_freq_mhz = fbdiv * 33333 / 1000;
    
    // The actual DDR clock is divided by the DDR3X divisor (typically 2)
    // DDR frequency = pll_freq_mhz / DDR3X_DIV
    uint32_t ddr_freq_mhz = pll_freq_mhz / ddr3x_divisor;
    
    if (debug) {
        printf("  Calculated: PLL=%lu MHz, DDR=%lu MHz\n", pll_freq_mhz, ddr_freq_mhz);
    }
    
    // Round to the nearest multiple for standard values
    if (ddr_freq_mhz >= 780 && ddr_freq_mhz <= 820) {
        if (debug) printf("  Detected: 800 MHz DDR\n");
        return 800; // 800 MHz
    } else if (ddr_freq_mhz >= 650 && ddr_freq_mhz <= 680) {
        if (debug) printf("  Detected: 667 MHz DDR\n");
        return 667; // 667 MHz
    } else if (ddr_freq_mhz >= 520 && ddr_freq_mhz <= 550) {
        if (debug) printf("  Detected: 533 MHz DDR\n");
        return 533; // 533 MHz
    } else {
        if (debug) printf("  Detected: %lu MHz DDR (non-standard)\n", ddr_freq_mhz);
        return ddr_freq_mhz; // Return calculated value if it does not match standard values
    }
}

/**
 * @brief Simple wrapper for backward compatibility
 */
int ps7_ddr_get_frequency_simple(void) {
    return ps7_ddr_get_frequency(0);
}

/**
 * @brief Reads DDR PLL configuration details
 * @param fbdiv Pointer to store FBDIV value (optional, can be NULL)
 * @param divisors Pointer to store divisors value (optional, can be NULL)
 * @return 0 if success, -1 if error
 */
int ps7_ddr_get_config(uint32_t *fbdiv, uint32_t *divisors) {
    // Read DDR PLL control register
    uint32_t ddr_pll_ctrl = Xil_In32(0xF8000104);
    
    // Extract FBDIV
    uint32_t read_fbdiv = (ddr_pll_ctrl >> 12) & 0x7F;
    
    // Read DDR divisors register
    uint32_t ddr_divisors = Xil_In32(0xF8000124);
    uint32_t ddr3x_divisor = (ddr_divisors >> 20) & 0x7;
    uint32_t ddr2x_divisor = (ddr_divisors >> 26) & 0x7;
    uint32_t read_divisors = (ddr2x_divisor << 8) | (ddr3x_divisor << 4);
    
    if (fbdiv) {
        *fbdiv = read_fbdiv;
    }
    if (divisors) {
        *divisors = read_divisors;
    }
    
    return 0;
}

/**
 * @brief Simple function to get silicon version
 */
int ps7GetSiliconVersion () {
  // Read PS version from MCTRL register [31:28]
  unsigned long mask = 0xF0000000;
  unsigned long *addr = (unsigned long*) 0XF8007080;
  int ps_version = (*addr & mask) >> 28;
  return ps_version;
}
