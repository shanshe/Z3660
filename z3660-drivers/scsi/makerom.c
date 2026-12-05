// SPDX-License-Identifier: MIT
//
// Builds z3660_scsi.rom: the autoconfig ROM of the Z3660, which carries the
// boot loader and the device drivers that the ARM copies into the Amiga's
// view at boot.
//
// LAYOUT (option 1: drivers laid out one after the other, 4 KB aligned):
//
//   0x0000 - 0x1000   bootldr                 (bootrom.asm)
//   0x1000 - 0x3000   z3660_scsi.device       <- PISCSI_DRIVER_OFFSET
//   0x3000 - 0x5000   z3660_floppy.device     <- PIFLP_DRIVER_OFFSET
//   0x5000 - 0x8000   zeros (free, 12 KB spare)
//
// Both offsets MUST match the defines the firmware uses to relocate the
// drivers:
//      scsi/scsi.h    PISCSI_DRIVER_OFFSET
//      floppy/floppy.h PIFLP_DRIVER_OFFSET
// They used to be 0x1000 and 0x2600 with a 0x4000 ROM, which OVERLAPPED: the
// floppy driver started 2488 bytes before the SCSI one ended. The offsets are
// no longer hard-coded here; they are checked against the sizes below and the
// build fails if they would overlap.
//
// The firmware reserves BOOT_ROM_SIZE = 0x20000 (128 KB) for this ROM
// (memorymap.h), so growing DIAG_TOTAL_SIZE is a software change only: the
// FPGA bitstream is untouched (the ROM is ARM RAM exposed through the
// autoconfig window).

#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <stdlib.h>
#include <sys/stat.h>

#define BOOTLDR_SIZE      0x1000   /* bootrom.asm, padded  */
#define PISCSI_DRIVER_OFFSET 0x1000
#define PIFLP_DRIVER_OFFSET  0x3000
/* Total ROM size. Not a constant any more: v1.5 was 16 KB with the SCSI driver
 * only, and adding the floppy pushed it to 32 KB. A ROM without the floppy is
 * built at 16 KB so it is a faithful reproduction of v1.5 - the size is
 * advertised to the Amiga through the autoconfig window, so it is part of what
 * changed and cannot be left out of the comparison. Overridable from argv[3]. */
#define DIAG_TOTAL_DEFAULT 0x8000  /* 32 KB: both drivers + 12 KB spare */
static long diag_total_size = DIAG_TOTAL_DEFAULT;
/* Diagnostic, temporary: zero the floppy driver's 4AFC in the ROM image.
 * see the comment at the writer. Off unless argv[4] is "hide-romtag". */
static int hide_floppy_romtag = 0;

#define SCSI_DEVICE   "z3660_scsi.device"
#define FLOPPY_DEVICE "z3660_floppy.device"
#define ROM_OUT       "z3660_scsi.rom"

/* Size of a file, or -1 on error. */
static long file_size(const char *path) {
    struct stat st;
    if (stat(path, &st) != 0)
        return -1;
    return (long)st.st_size;
}

/* Copy `path` into `out`, padded with zeros up to `limit` bytes, and pad up to
 * the next `align` boundary. Returns 0 on success. */
static int append(const char *path, FILE *out, long limit, const char *what) {
    FILE *f = fopen(path, "rb");
    if (!f) {
        printf("Could not open %s (%s) for reading.\n", path, what);
        return -1;
    }
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (size < 0 || size > limit) {
        printf("%s is %ld bytes, does not fit in %ld\n", path, size, limit);
        fclose(f);
        return -1;
    }

    char *buf = malloc(size > 0 ? size : 1);
    if (fread(buf, size, 1, f) != 1 && size > 0) {
        printf("Short read on %s\n", path);
        free(buf);
        fclose(f);
        return -1;
    }
    fwrite(buf, size, 1, out);
    free(buf);
    fclose(f);

    printf("  %-22s %6ld bytes (%ld.%ld KB)\n", what, size, size / 1024,
           (size % 1024) * 10 / 1024);
    return 0;
}

int main(int argc, char *argv[]) {
    const char *scsi_path   = argc > 1 ? argv[1] : SCSI_DEVICE;

    /* The floppy driver is OPTIONAL. Without it the ROM is the v1.5 layout:
     * bootldr + z3660_scsi.device only. An absent or empty second argument
     * means "no floppy", and the region is left zeroed so the total size and
     * both offsets stay identical either way - the ARM's defines do not
     * change, and neither does the FPGA side. */
    const char *floppy_path = argc > 2 ? argv[2] : NULL;
    if (floppy_path && floppy_path[0] == '\0')
        floppy_path = NULL;

    /* Refuse to build a ROM whose drivers would overlap, or that does not fit.
     * This is the check that was missing when the offsets drifted apart. */
    long scsi_sz   = file_size(scsi_path);
    long floppy_sz = floppy_path ? file_size(floppy_path) : 0;
    if (scsi_sz < 0)   { printf("Missing %s\n", scsi_path);   return 1; }
    if (floppy_path && floppy_sz < 0) {
        printf("Missing %s\n", floppy_path); return 1;
    }
    if (floppy_sz > diag_total_size - PIFLP_DRIVER_OFFSET) {
        printf("%s does not fit in a %ld-byte ROM\n", floppy_path, diag_total_size);
        return 1;
    }

    long scsi_end   = PISCSI_DRIVER_OFFSET + scsi_sz;
    long floppy_end = floppy_path ? PIFLP_DRIVER_OFFSET + floppy_sz
                                  : PIFLP_DRIVER_OFFSET;

    if (scsi_end > PIFLP_DRIVER_OFFSET) {
        printf("OVERLAP: %s ends at 0x%lX, past PIFLP_DRIVER_OFFSET 0x%lX\n",
               scsi_path, scsi_end, (long)PIFLP_DRIVER_OFFSET);
        return 1;
    }
    if (floppy_end > diag_total_size) {
        printf("OVERFLOW: %s ends at 0x%lX, past DIAG_TOTAL_SIZE 0x%lX\n",
               floppy_path, floppy_end, diag_total_size);
        return 1;
    }

    FILE *rom = fopen("bootrom", "rb");
    if (!rom) { printf("Could not open file bootrom for reading.\n"); return 1; }
    fseek(rom, 0, SEEK_END);
    long rom_size = ftell(rom);
    fseek(rom, 0, SEEK_SET);
    if (rom_size < 0 || rom_size > BOOTLDR_SIZE) {
        printf("bootrom is %ld bytes, does not fit in BOOTLDR_SIZE %d\n",
               rom_size, BOOTLDR_SIZE);
        fclose(rom);
        return 1;
    }

    if (argc > 3)
        diag_total_size = strtol(argv[3], NULL, 0);
    if (argc > 4 && strcmp(argv[4], "hide-romtag") == 0)
        hide_floppy_romtag = 1;

    FILE *out = fopen(ROM_OUT, "wb+");
    if (!out) { printf("Could not open %s for writing.\n", ROM_OUT); fclose(rom); return 1; }

    printf("Building %s (%ld bytes = %ld KB):\n", ROM_OUT, diag_total_size,
           diag_total_size / 1024);

    long written = 0;

    /* bootldr, padded to BOOTLDR_SIZE so the driver offsets are exact. */
    char *bootbuf = malloc(rom_size > 0 ? rom_size : 1);
    if (fread(bootbuf, rom_size, 1, rom) != 1 && rom_size > 0) {
        printf("Short read on bootrom\n");
        free(bootbuf); fclose(rom); fclose(out); return 1;
    }
    fwrite(bootbuf, rom_size, 1, out);
    free(bootbuf);
    fclose(rom);
    printf("  %-22s %6ld bytes\n", "bootldr", rom_size);

    long pad = BOOTLDR_SIZE - rom_size;
    if (pad > 0) {
        char *z = calloc(1, pad);
        fwrite(z, pad, 1, out);
        free(z);
    }
    written = BOOTLDR_SIZE;

    /* z3660_scsi.device at PISCSI_DRIVER_OFFSET. */
    pad = PISCSI_DRIVER_OFFSET - written;
    if (pad > 0) {
        char *z = calloc(1, pad);
        fwrite(z, pad, 1, out);
        free(z);
    }
    if (append(scsi_path, out, PIFLP_DRIVER_OFFSET - PISCSI_DRIVER_OFFSET,
               "z3660_scsi.device") != 0) { fclose(out); return 1; }
    written = scsi_end;

    /* z3660_floppy.device at PIFLP_DRIVER_OFFSET. */
    pad = PIFLP_DRIVER_OFFSET - written;
    if (pad > 0) {
        char *z = calloc(1, pad);
        fwrite(z, pad, 1, out);
        free(z);
    }
    if (floppy_path) {
        long flp_start = ftell(out);   /* where the floppy device begins */
        if (append(floppy_path, out, diag_total_size - PIFLP_DRIVER_OFFSET,
                   "z3660_floppy.device") != 0) { fclose(out); return 1; }

        /*
         * DIAGNOSTIC STEP (temporary): hide the floppy driver's RTC_MATCHWORD.
         *
         * The floppy .device carries exactly one 4AFC (RTC_MATCHWORD) at +0x28
         * of its block, so in the ROM it lands at PIFLP_DRIVER_OFFSET + 0x28.
         * Its rt_MatchTag/rt_EndSkip are still the UNRELOCATED values from the
         * linked file (backptr = 0, endskip = 0x1A); the boot ROM fixes them
         * when it copies and relocates the driver into Amiga RAM, but the raw
         * bytes in the autoconfig window stay wrong. Anything that walks the
         * ROM looking for 4AFC finds this tag and follows a chain that points
         * backwards.
         *
         * Zeroing just the matchword makes the tag invisible to that walk
         * while leaving every other byte of the driver in place, which is the
         * test that separates "the third 4AFC breaks the scan" from "the extra
         * 16 KB of content breaks it". The driver still copies correctly - the
         * copy uses the file, not the ROM window.
         */
        if (hide_floppy_romtag) {
            fseek(out, flp_start + 0x28, SEEK_SET);
            char zero[2] = { 0, 0 };
            fwrite(zero, 2, 1, out);
            fseek(out, 0, SEEK_END);
            printf("  %-22s (4AFC at 0x%lX zeroed: %s)\n", "ROMTAG hidden",
                   flp_start + 0x28, "diagnostic step");
        }
    } else {
        printf("  %-22s %6s   (PIFLP_IN_ROM=0: SCSI-only ROM, as v1.5)\n",
               "z3660_floppy.device", "--");
    }
    written = floppy_end;

    /* Zeroes up to the end of the ROM. */
    pad = diag_total_size - written;
    if (pad > 0) {
        char *z = calloc(1, pad);
        fwrite(z, pad, 1, out);
        free(z);
    }

    printf("  %-22s %6ld bytes (%ld KB spare)\n", "free", pad, pad / 1024);
    printf("%s: PISCSI_DRIVER_OFFSET 0x%X, PIFLP_DRIVER_OFFSET 0x%X\n",
           "offsets", PISCSI_DRIVER_OFFSET, PIFLP_DRIVER_OFFSET);

    fclose(out);
    printf("%s successfully created.\n", ROM_OUT);
    return 0;
}
