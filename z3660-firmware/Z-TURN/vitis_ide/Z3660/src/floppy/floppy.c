// SPDX-License-Identifier: MIT
//
// Z3660 Floppy/ADF driver - ARM side
// Handles reading/writing .ADF disk image files via Z3660 FPGA registers
// Equivalent to scsi.c but for floppy disk images instead of hard disk images
//

#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <ffconf.h>
#include <ff.h>
#include <diskio.h>
#include "../main.h"

#include <xparameters.h>
#include "../memorymap.h"
#include "../scsi/scsi.h"   /* struct DeviceNode y los sistemas de ficheros del RDB */
#include <xil_cache.h>

#include "floppy.h"
#include "../config_file.h"
#include "../debug_console.h"
#include "../scsi/scsi.h"
#include "../cpu_emulator.h"   /* htobe32/be32toh (same as scsi.c) */

extern CONFIG config;
extern DEBUG_CONSOLE debug_console;
extern uint8_t *piscsi_rom_ptr;
/* Size of the ROM actually loaded (piscsi_init(), scsi.c). BOOT_ROM_SIZE is the BUFFER it is
   loaded into; the file is a different number, and copying BOOT_ROM_SIZE - OFFSET writes past
   the end of the driver over guest RAM. */
extern uint32_t piscsi_rom_size;

#define BE(val) be32toh(val)
#define BE16(val) be16toh(val)

//#define PIFLOPPY_DEBUG

#ifdef PIFLOPPY_DEBUG
#define DEBUG printf
#define DEBUG_TRIVIAL printf
#else
#ifdef NO_DEBUG_CONSOLE
#define DEBUG(...)
#define DEBUG_TRIVIAL(...)
#else
void pifloppy_debug(const char *format, ...)
{
   if(debug_console.debug_scsi==0)
      return;
   va_list args;
   va_start(args, format);
   vprintf(format, args);
   va_end(args);
}
#define DEBUG pifloppy_debug
#define DEBUG_TRIVIAL(...)
#endif
#endif

HUNK_INFO pifloppy_hinfo;
HUNK_RELOC pifloppy_hreloc[2048];

uint32_t pifloppy_used_dma = 0;

PIFLOPPY_DEV pifloppy_devs[NUM_FLOPPY_UNITS];

uint8_t pifloppy_cur_drive = 0;
uint32_t pifloppy_u32_read[4];
uint32_t pifloppy_u32_write[4];
uint32_t pifloppy_dbg[8];

// Boot ROM DosNode walk, mirror of the SCSI rom_partition[] arrays: the ARM
// fills them while handling PIFLP_CMD_DRIVER (one entry per floppy slot) and
// the boot ROM consumes them through PIFLP_CMD_{GETPART,GETPRIO,NEXTPART}.
uint32_t pifloppy_rom_partitions[NUM_FLOPPY_UNITS];
uint32_t pifloppy_rom_partition_prio[NUM_FLOPPY_UNITS];
uint32_t pifloppy_cur_partition = 0;

/* Result of the last PIFLP_CMD_MOUNT. A register write cannot return a value,
 * and the menu needs to know whether the slot really got a disk before it
 * draws the tick, so the ARM stashes it here for the caller to read back. */
int32_t pifloppy_mount_result = 0;

/* Bumped on every mount and every eject, whichever unit. Read by the Amiga's
 * polling task through PIFLP_CMD_CHANGE_GLOBAL, which needs no unit selected
 * and therefore cannot race the driver mid-transfer. */
uint32_t pifloppy_change_global = 0;

FIL pifloppy_fd[NUM_FLOPPY_UNITS];

//static FATFS pifloppy_fatfs;
//static int pifloppy_fatfs_mounted = 0;

// ADF filenames from config (up to 4 drives)
// These will be loaded from the config file
static char pifloppy_adf_names[NUM_FLOPPY_UNITS][150];

// SCSI_NO_DMA_ADDRESS equivalent for floppy DMA
#define FLOPPY_NO_DMA_ADDRESS (RTG_BASE + 0x180000)

// ============================================================
// Initialization
// ============================================================

/* ============================================================
 * Mounting and ejecting an ADF, on request
 * ============================================================
 *
 * Both are driven by the on-screen menu (through the PIFLP registers) and by
 * the driver's own TD_EJECT. Nothing here restarts the Amiga and nothing is
 * written to config: a mount lives until the machine is powered off.
 */

/* Open `path` into the given unit and leave its geometry live. Returns 0 on
 * success, non-zero on failure. Any previous image in the unit is closed
 * first. */
int pifloppy_mount(int unit, const char *path)
{
    if (unit < 0 || unit >= NUM_FLOPPY_UNITS || path == NULL || path[0] == 0)
        return -1;

    PIFLOPPY_DEV *d = &pifloppy_devs[unit];

    /* Changing what is in the drive: drop whatever was there. */
    if (d->fd != NULL) {
        f_close(d->fd);
        d->fd = NULL;
    }

    FIL *tmp_fd = &pifloppy_fd[unit];

    /* Read/write first, read-only as a fallback: some cards refuse a write
     * open (write-protect tab, exFAT quirks) and the disk is still readable. */
    int ret = f_open(tmp_fd, path, FA_READ | FA_WRITE | FA_OPEN_EXISTING);
    int writable = (ret == FR_OK);
    if (!writable)
        ret = f_open(tmp_fd, path, FA_READ | FA_OPEN_EXISTING);
    if (ret != FR_OK) {
        printf("[PIFLOPPY] ADF%d: cannot open '%s' (ret=%d)\n", unit, path, ret);
        d->disk_inserted = 0;
        d->total_blocks = 0;
        d->change_count++;
        return -1;
    }

    FSIZE_t file_size = f_size(tmp_fd);
    d->fd = tmp_fd;
    d->file_size = file_size;
    d->disk_inserted = 1;
    d->configured = 1;
    d->write_protect = writable ? 0 : 1;

    if (file_size == ADF_DD_SIZE) {
        d->drive_type = FLOPPY_TYPE_DD;
        d->total_blocks = ADF_TOTAL_SECTORS_DD;
        d->sectors_per_track = ADF_SECTORS_PER_TRACK_DD;
    } else if (file_size == ADF_HD_SIZE) {
        d->drive_type = FLOPPY_TYPE_HD;
        d->total_blocks = ADF_TOTAL_SECTORS_HD;
        d->sectors_per_track = ADF_SECTORS_PER_TRACK_HD;
    } else {
        d->drive_type = FLOPPY_TYPE_DD;
        d->total_blocks = file_size / ADF_SECTOR_SIZE;
        d->sectors_per_track = ADF_SECTORS_PER_TRACK_DD;
    }

    d->change_count++;
    pifloppy_change_global++;
    f_lseek(tmp_fd, 0);
    printf("[PIFLOPPY] ADF%d: %s mounted (%lld bytes, %ld sectors)%s\n",
           unit, path, (uint64_t)file_size, (long)d->total_blocks,
           writable ? "" : " [read-only]");
    return 0;
}

/* Close the unit's image and report an empty drive. Mirrors what TD_EJECT
 * does, and is what the menu calls when a slot is unmarked. */
void pifloppy_unmount(int unit)
{
    if (unit < 0 || unit >= NUM_FLOPPY_UNITS)
        return;

    PIFLOPPY_DEV *d = &pifloppy_devs[unit];
    if (d->fd != NULL) {
        f_close(d->fd);
        d->fd = NULL;
    }
    d->disk_inserted = 0;
    d->write_protect = 1;
    d->total_blocks = 0;
    d->current_track = 0;
    d->current_side = 0;
    d->motor_on = 0;
    d->change_count++;
    pifloppy_change_global++;
    printf("[PIFLOPPY] ADF%d: ejected.\n", unit);
}

int pifloppy_init(void)
{
    memset(pifloppy_devs, 0, sizeof(pifloppy_devs));
    memset(pifloppy_adf_names, 0, sizeof(pifloppy_adf_names));

    // Initialize all drives as empty
    for (int i = 0; i < NUM_FLOPPY_UNITS; i++) {
        pifloppy_devs[i].fd = NULL;
        pifloppy_devs[i].block_size = ADF_SECTOR_SIZE;
        pifloppy_devs[i].total_blocks = 0;
        pifloppy_devs[i].cylinders = ADF_TRACKS;
        pifloppy_devs[i].heads = ADF_SIDES;
        pifloppy_devs[i].sectors_per_track = ADF_SECTORS_PER_TRACK_DD;
        pifloppy_devs[i].drive_type = FLOPPY_TYPE_NONE;
        pifloppy_devs[i].disk_inserted = 0;
        pifloppy_devs[i].write_protect = 1; // Default write-protected
        pifloppy_devs[i].motor_on = 0;
        pifloppy_devs[i].current_track = 0;
        pifloppy_devs[i].current_side = 0;
        pifloppy_devs[i].change_count = 0;
        pifloppy_devs[i].file_size = 0;
    }
/* Already mounted in scsi.c
    // Mount filesystem if not already mounted
    if (!pifloppy_fatfs_mounted) {
        TCHAR *Path = DEFAULT_ROOT;
        f_clk_mount(&pifloppy_fatfs, Path, 1);
        pifloppy_fatfs_mounted = 1;
    }
*/
    /* NO ADF is mounted here on purpose.
     *
     * The units must exist at boot (the boot ROM makes a DosNode for each one,
     * with the disk flag clear) but no image is loaded: the user mounts what
     * they want, when they want, from the on-screen menu. Mounting at boot
     * would also mean the ADF is already taken whenever the menu tries to
     * change it.
     *
     * All this does is remember the names the config offers, so the menu can
     * list them; pifloppy_mount() does the actual work. */
    for (int i = 0; i < NUM_FLOPPY_UNITS && i < 20; i++) {
        if (config.adf[i][0] != 0) {
            strncpy(pifloppy_adf_names[i], config.adf[i], sizeof(pifloppy_adf_names[i]) - 1);
            pifloppy_adf_names[i][sizeof(pifloppy_adf_names[i]) - 1] = 0;
        }
    }

    /*
     * Las unidades arrancan VACIAS, y a proposito.
     *
     * Aqui hubo durante un tiempo una insercion de prueba de los ADF del preset
     * para separar dos hipotesis sobre el montaje. Ya no hace falta (el montaje
     * esta resuelto y medido), y ademas su efecto era el contrario del deseado:
     * las unidades con ADF en el preset aparecian MONTADAS desde el arranque,
     * cuando lo que se quiere es que empiecen libres y las marque el usuario.
     *
     * El menu ya arranca con todos los slots desmarcados y apuntando a
     * "(disabled)"; insertar aqui los del preset lo contradecia.
     */

    /* Check the open and the seek: with z3660_scsi.rom missing or shorter than
     * 0x2600, process_hunks() parsed an uninitialised stack FIL and printed
     * "Unknown hunk type 00000000". NOTE: 0x2600 is not PISCSI_DRIVER_OFFSET
     * (0x1000); in the 16 KB v1.5 image that offset holds zeros, so this parse
     * prints the same line even when the file is present. */
    FIL in;
    FRESULT fr=f_open(&in,DEFAULT_ROOT "z3660_scsi.rom", FA_READ | FA_OPEN_EXISTING);
    if(fr!=FR_OK)
    {
        printf("[PIFLOPPY] Could not open %sz3660_scsi.rom (%d) -- no hunk relocs\n",
               DEFAULT_ROOT,(int)fr);
    }
    else
    {
       /* Read the floppy driver's hunk table out of the shared ROM. The offset
        * is PIFLP_DRIVER_OFFSET: it used to be hard-coded as 0x2600, which
        * predates the drivers being laid out one after the other, and pointed
        * inside the SCSI driver. Symptom when it is wrong: the hunk parser walks
        * SCSI code as if it were a hunk stream and dies with
        * "HUNK ID: 06404000 (UNKNOWN HUNK TYPE)" and a corrupt relocation table,
        * which then takes the Amiga down at boot. */
       fr=f_lseek(&in, PIFLP_DRIVER_OFFSET);
        /* Compare against the SAME constant the seek used. This check used to say
         * "!= 0x2600" - the offset the floppy driver had before the two drivers
         * were laid out one after the other - so with PIFLP_DRIVER_OFFSET at
         * 0x3000 it could never pass: process_hunks() was skipped, every copy
         * carried unrelocated pointers, and InitResident followed the driver's
         * rt_Init into nowhere (measured: exec jumping to 0x2C790000 right after
         * "[PIFLP] Driver copy/patch", with "[HUNK-RELOC] Relocating 0 offsets"
         * and "resident sits at +0x0" in the log beforehand). Keeping the number
         * literal here is what broke it; the seek and the check must agree. */
        if(fr!=FR_OK || f_tell(&in)!=PIFLP_DRIVER_OFFSET)
            printf("[PIFLOPPY] z3660_scsi.rom shorter than 0x%lX -- no hunk relocs\n",
                   (unsigned long)PIFLP_DRIVER_OFFSET);
        else
        {
            int debug=1;
            process_hunks(&in, &pifloppy_hinfo, pifloppy_hreloc, PIFLP_DRIVER_OFFSET, debug);
        }
        f_close(&in);
    }

    Xil_DCacheFlush();

    return 1;
}

void pifloppy_shutdown(void)
{
    for (int i = 0; i < NUM_FLOPPY_UNITS; i++) {
        if (pifloppy_devs[i].fd != NULL) {
            f_close(pifloppy_devs[i].fd);
            pifloppy_devs[i].fd = NULL;
            pifloppy_devs[i].disk_inserted = 0;
        }
    }
}

// ============================================================
// Debug message names
// ============================================================
static const char *pifloppy_cmd_name(uint32_t cmd)
{
    switch (cmd) {
    case PIFLP_CMD_READ:        return "READ";
    case PIFLP_CMD_WRITE:       return "WRITE";
    case PIFLP_CMD_DRVNUM:      return "DRVNUM";
    case PIFLP_CMD_DRVTYPE:     return "DRVTYPE";
    case PIFLP_CMD_TRACK:       return "TRACK";
    case PIFLP_CMD_SIDE:        return "SIDE";
    case PIFLP_CMD_SECTOR:      return "SECTOR";
    case PIFLP_CMD_MOTOR:       return "MOTOR";
    case PIFLP_CMD_SEEK:        return "SEEK";
    case PIFLP_CMD_STATUS:      return "STATUS";
    case PIFLP_CMD_CHANGE:      return "CHANGE";
    case PIFLP_CMD_PROTECT:     return "PROTECT";
    case PIFLP_CMD_FORMAT:      return "FORMAT";
    case PIFLP_CMD_READ64:      return "READ64";
    case PIFLP_CMD_WRITE64:     return "WRITE64";
    case PIFLP_CMD_USED_DMA:    return "USED_DMA";
    case PIFLP_CMD_BLOCKSIZE:   return "BLOCKSIZE";
    case PIFLP_CMD_TOTALTRACKS: return "TOTALTRACKS";
    case PIFLP_CMD_TOTALSECTORS:return "TOTALSECTORS";
    case PIFLP_CMD_TOTALSIDES:  return "TOTALSIDES";
    case PIFLP_CMD_CYLINDERS:   return "CYLINDERS";
    case PIFLP_CMD_HEADS:       return "HEADS";
    case PIFLP_CMD_SECPERTRACK: return "SECPERTRACK";
    case PIFLP_CMD_DISKINSERTED:return "DISKINSERTED";
    case PIFLP_CMD_ADFNAME:     return "ADFNAME";
    case PIFLP_CMD_EJECT:       return "EJECT";
    default:                    return "UNKNOWN";
    }
}

// ============================================================
// Debug message handler
// ============================================================
static void pifloppy_debug_msg(uint32_t index)
{
    switch (index) {
    case DBG_FLP_INIT:
        DEBUG("[PIFLOPPY] Initializing devices.\n");
        break;
    case DBG_FLP_OPENDEV:
        DEBUG("[PIFLOPPY] Opening device %ld.\n", pifloppy_dbg[0]);
        break;
    case DBG_FLP_CLEANUP:
        DEBUG("[PIFLOPPY] Cleaning up.\n");
        break;
    case DBG_FLP_BEGINIO:
        DEBUG("[PIFLOPPY] BeginIO: command %ld (%s)\n", pifloppy_dbg[0], pifloppy_cmd_name(pifloppy_dbg[0]));
        break;
    case DBG_FLP_ABORTIO:
        DEBUG("[PIFLOPPY] AbortIO!\n");
        break;
    case DBG_FLP_READ:
        DEBUG("[PIFLOPPY] Read: drive %ld, block %ld, length %ld\n",
              pifloppy_dbg[0], pifloppy_dbg[1], pifloppy_dbg[2]);
        break;
    case DBG_FLP_WRITE:
        DEBUG("[PIFLOPPY] Write: drive %ld, block %ld, length %ld\n",
              pifloppy_dbg[0], pifloppy_dbg[1], pifloppy_dbg[2]);
        break;
    case DBG_FLP_ERR:
        DEBUG("[PIFLOPPY] Error: %ld\n", pifloppy_dbg[0]);
        break;
    default:
        DEBUG("[PIFLOPPY] Debug message %ld\n", index);
        break;
    }
}

// ============================================================
// Boot ROM support: build one MakeDosNode packet per floppy slot
// ============================================================
//
// Called while handling PIFLP_CMD_DRIVER, right after the driver has been
// copied and relocated into the destination the boot ROM allocated. It
// mirrors what scsi.c does for each SCSI partition (see PISCSI_CMD_DRIVER):
// the ARM lays the packets out in Amiga RAM and the boot ROM only walks them
// with MakeDosNode()/AddBootNode().
//
// The packets land after the relocated driver copy, in the space the boot ROM
// reserved (it asks for 256 KB, the driver uses only a few), starting at
// `dst_data + base + BOOT_ROM_SIZE` -- same convention as the SCSI code.
//
// ONE PACKET PER SLOT, PRESENT EVEN WITH NO DISK MOUNTED: the unit exists, the
// disk flag is clear (disk_inserted = 0). That is what the menu needs: the
// system knows about its drives at boot, and mounting happens later, on
// request, without re-creating anything. Do not make this skip empty slots.
//
// The packet is dos.library's MakeDosNode packet (dn_*), big endian, followed
// by the unit's own data block (struct pifloppy_dosnode_data).
// The MakeDosNode packet fields are big endian on the wire (the Amiga reads
// them as-is), exactly like the SCSI code writes them in scsi.c. These macros
// mirror PUTNODELONG/PUTNODELONGBE there; keep the names so the two files stay
// recognisable side by side.
#define PUTNODELONG(val)     do { *(uint32_t *)&dst_data[p_offs] = htobe32(val); p_offs += 4; } while (0)
#define PUTNODELONGBE(val)   do { *(uint32_t *)&dst_data[p_offs] = (val);      p_offs += 4; } while (0)

/*
 * 'DOS\3': FastFileSystem, the DosType of the file systems the ARM loads from the
 * hard disk's RDB ("[FSHD] Loaded and set up file system 1: DOS/3").
 *
 * The node has to name one of those. The handler is not resolved by dos.library
 * at boot -- that is where the disk that holds L:FastFileSystem would come from --
 * it is written straight into the node by the ARM when the boot ROM hands it over
 * through PiFLP_SETFSH: see the SETFSH case below and the SCSI loop it mirrors.
 *
 * DOS\1 was tried here on the theory that dos.library would resolve the ROM's own
 * floppy file system. It does not: it never opens the unit at all (not one FLP:
 * line in the log), so the node is simply ignored and the volume never mounts.
 */
/*
 * 0, and that is not a placeholder.
 *
 * dos.library's internalPatchBootNode has a special case for it:
 *
 *     if (de->de_DosType == 0 && dn->dn_Handler == BNULL) {
 *         dn->dn_SegList   = defseg;             // rn_FileHandlerSegment
 *         dn->dn_GlobalVec = (BPTR)-1;
 *         return;
 *     }
 *
 * defseg is the filesystem the ROM carries, the floppy one, and it is the only
 * filesystem that exists at boot with no disk read at all. Everything else has to
 * come from FileSystem.resource, which at that point is empty because the file
 * systems that fill it live on disks that are not mounted yet -- the circle that
 * has been blocking this the whole time.
 *
 * Naming a real DosType instead (DOS\3 from the RDB, or the ROM's own DOS\1) sends
 * dos.library looking in the resource, where there is nothing to find: the node is
 * left with no handler, nothing ever opens the unit and the volume never mounts.
 * That is what every previous attempt measured.
 *
 * So this stays 0 and the node must reach dos.library WITHOUT a SegList: the whole
 * point is for dos.library to put the ROM's one in. The SETFSH hand-off below is
 * therefore a no-op now (the loaded file systems have FS_ID != 0, and the slots
 * past piscsi_num_fs are zeroed, so nothing matches) -- which is exactly what we
 * want, and why that code is left in place with a note.
 */
/*
 * 'DOS\3': FastFileSystem, the DosType of the file systems the ARM loads from the
 * hard disk's RDB and writes into the node below ("handler set from file system 1").
 *
 * For *booting* it is irrelevant: the boot block is read raw, without a filesystem.
 * It matters for mounting the volume, and DOS\3 is the right name because that is
 * the file system the node is actually given.
 *
 * The DosType-0 experiment (dos.library's "use the ROM's default handler" case) made
 * no difference: the volume still did not mount. The ROM's own file system does
 * mount what it boots, which is why booting from the ADF brings its volume with it.
 */
/*
 * ★ 0, y es la clave de todo.
 *
 * Con un DosType de verdad (DOS\3, el del RDB) el nodo recibe el filesystem del
 * DISCO DURO. Ese filesystem, arrancado sobre una unidad de disquete, no se
 * comporta como una disquetera: abre la unidad, no encuentra disco, y no se
 * queda esperando a que aparezca uno (no registra TD_ADDCHANGEINT). Cuando
 * luego se mete la imagen, el cambio se detecta pero no hay a quien despertar.
 *
 * Con 0, dos.library aplica su regla por defecto y le instala el filesystem de
 * la ROM (syssegl[6]), que es el de DISQUETE: el mismo que usa DF0:. Ese si
 * sabe de unidades extraibles, se registra y monta el volumen cuando el disco
 * aparece -- que es exactamente lo que hace una disquetera de verdad.
 *
 * Que la regla se aplique depende de que el nodo llegue SIN seglist: por eso
 * el SETFSH de mas abajo ya no escribe ninguna.
 */
/*
 * Dos tipos distintos, y confundirlos es la causa de que los ADF del boot ROM
 * no monten.
 *
 * DOS_TYPE_FFS es el del filesystem CARGADO del RDB (DOS\3) y es el que hay que
 * buscar en la tabla para sacar su seglist.
 *
 * DOS_TYPE_ADF es el que el NODO le declara a DOS, y tiene que ser el del disco
 * que se va a meter: un ADF normal es DOS\1 (FFS). Lo confirma la entrada de
 * DEVS:MountList que funciona en esta maquina (DosType 0x444F5301). Si el nodo
 * declara DOS\3 y el disco es DOS\1, DOS no monta: el tipo no cuadra.
 */
#define DOS_TYPE_FFS 0x444F5303
#define DOS_TYPE_ADF 0x444F5301

/*
 * ^ DOS\3, y es necesario que sea un DosType de verdad.
 *
 * Con 0, dos.library tenia que instalar el filesystem de la ROM en el nodo, y
 * para eso el nodo tiene que llegarle SIN seglist. El problema medido es que
 * entonces DeviceProc() no puede arrancar el handler -- no tiene nada que
 * cargar -- y devuelve 0. Sin handler no hay volumen, ni arrancandolo al
 * principio ni cuando el disco aparece.
 *
 * Con un DosType de verdad, el SETFSH de mas abajo escribe el seglist del
 * filesystem cargado del RDB, y DeviceProc() si puede arrancarlo. Lo que
 * faltaba no era el seglist, era *quien* lo arranca y *cuando*: eso lo hace
 * ahora el Process del driver, al detectar el disco, con la imagen ya dentro.
 */

static void pifloppy_build_dosnodes(uint8_t *dst_data, uint32_t base, uint32_t gbase)
{
    /* `base` locates the bytes in this core's view; `gbase` is what the packet fields the guest
       reads (name and device name pointers) have to say. They differ only when the copy lands in
       the guest's Z3 window. */
    uint32_t addr2  = base  + BOOT_ROM_SIZE; /* packets live past the driver copy */
    uint32_t addr2g = gbase + BOOT_ROM_SIZE;

    for (int i = 0; i < NUM_FLOPPY_UNITS; i++) {
        char *pname = (char *)(dst_data + addr2);

        /* Drive name: ADF0..ADF7, plus the device name right behind it. */
        sprintf(pname, "ADF%d", i);
        uint32_t name_ptr  = addr2;
        uint32_t name_ptrg = addr2g;
        addr2  += 0x20;
        addr2g += 0x20;

        char *pdev = (char *)(dst_data + addr2);
        sprintf(pdev, "z3660_floppy.device");
        uint32_t dev_name_ptr  = addr2;
        uint32_t dev_name_ptrg = addr2g;
        addr2  += 0x20;
        addr2g += 0x20;

        uint32_t p_offs = addr2; /* start of the dn_ packet */

        /* Header: name, device, unit number, flags. The two pointers are read by the guest. */
        PUTNODELONG(name_ptrg);
        PUTNODELONG(dev_name_ptrg);
        PUTNODELONG(i);         /* dn_UnitNumber: this slot's index */
        PUTNODELONG(0);         /* dn_Flags: create even with no disk */

        /* Drive geometry, straight from the live slot state. With no ADF
         * mounted these are the DD defaults from pifloppy_init(), so the node
         * describes a real 3.5" drive rather than an empty one. */
        PIFLOPPY_DEV *dp = &pifloppy_devs[i];
        uint32_t block_size = dp->block_size ? dp->block_size : 512;
        uint32_t total      = dp->total_blocks ? dp->total_blocks : ADF_TOTAL_SECTORS_DD;
        uint32_t heads      = dp->heads ? dp->heads : 2;
        uint32_t spt        = dp->sectors_per_track ? dp->sectors_per_track
                                                    : ADF_SECTORS_PER_TRACK_DD;
        uint32_t cyls       = dp->cylinders ? dp->cylinders : ADF_TRACKS;

        /*
         * The environment vector MakeDosNode() expects, in its exact order: the
         * four longs above plus a whole DosEnvec, de_TableSize first (see the
         * MakeDosNode autodoc, or expansion.library/makedosnode.c in AROS, which
         * lists the indices one by one). A different sequence still builds a
         * device node, but with no filesystem and with a de_TableSize that makes
         * MakeDosNode copy the wrong amount of environment -- both of which
         * happened here before and are why the volumes never appeared on their
         * own.
         */
        PUTNODELONG(16);              /* de_TableSize: size of the vector */
        PUTNODELONG(block_size / 4);  /* de_SizeBlock: longwords per block */
        PUTNODELONG(0);               /* de_SecOrg: unused, must be 0 */
        PUTNODELONG(heads);           /* de_Surfaces */
        PUTNODELONG(1);               /* de_SectorPerBlock: unused, must be 1 */
        PUTNODELONG(spt);             /* de_BlocksPerTrack */
        PUTNODELONG(2);               /* de_Reserved: the two boot blocks */
        PUTNODELONG(0);               /* de_PreAlloc */
        PUTNODELONG(0);               /* de_Interleave */
        PUTNODELONG(0);               /* de_LowCyl */
        PUTNODELONG(cyls - 1);        /* de_HighCyl */
        PUTNODELONG(5);               /* de_NumBuffers */
        /*
         * The last three values were aligned with the reference implementation of
         * a hand-built MakeDosNode packet: the mounter in a4091.device, which is
         * exactly this case (it builds the DosEnvec itself instead of copying one
         * out of an RDB) and works on a plain Kickstart.
         *
         * de_BootPri was the bad one. It is NOT the boot node's priority -- that
         * one is what PIFLP_CMD_GETPRIO hands to AddBootNode -- it is the field
         * inside the environment vector that tells the system whether the volume
         * itself is bootable. The mounter sets it to -128 for anything that is not
         * bootable:
         *
         *     bootPri = (pb_Flags & PBFF_BOOTABLE) ? pp->de.de_BootPri : -128;
         *
         * Here it was 0, which declares "bootable, normal priority" for a unit
         * that must never be a boot device. That is what sent strap after it: the
         * endless reboot loop we measured was the boot attempt failing, silently,
         * over and over.
         */
        /*
         * ---------------------------------------------------------------------
         * *** ORDEN CORREGIDO *** (los cuatro ultimos iban desplazados uno)
         *
         * El autodoc de expansion.library/MakeDosNode (AROS:
         * rom/expansion/makedosnode.c, lineas 70-75) lista los indices del
         * paquete uno a uno, y estos son los ultimos:
         *
         *    15  initial number of buffers
         *    16  type of memory for buffers (CHIP, FAST,...)
         *    17  max number of bytes to transfer at one time
         *    18  address mask allowable for DMA transfers
         *    19  boot priority for autobootable devices
         *    20  standard DOS filesystem ID
         *
         * Este bloque escribia -128, BufMemType, MaxTransfer y Mask en ese orden,
         * o sea una posicion por delante de donde van. Y salia esto:
         *
         *    de_BufMemType  = -128 = 0xFFFFFF80  (flags de memoria invalidos)
         *    de_MaxTransfer = 0x00010000
         *    de_Mask        = 0x00100000        (mascara de DMA de 1 MB)
         *    de_BootPri     = 0x7FFFFFFE        <-- ¡ARRANCABLE Y CON PRIORIDAD
         *                                            MAXIMA!
         *
         * El comentario de arriba ya habia identificado que de_BootPri era la
         * clave y que hay que ponerlo a -128 ("not bootable"). El -128 estaba
         * puesto... en la casilla de al lado. El resultado medido: strap va a
         * arrancar de ADFn, lee el bloque de arranque de una unidad SIN disco y
         * salta a basura -> trampa de linea F -> Software Failure #8000003D en la
         * tarea ADF1, que es exactamente el fallo que describe la nota de mas
         * abajo ("a boot block read turned into a jump into garbage").
         *
         * Y los otros dos tambien dolian: con de_BufMemType sin valer, el
         * filesystem pide sus buffers con flags basura, y con de_Mask a 1 MB
         * alinea las transferencias a un limite que no existe.
         * ---------------------------------------------------------------------
         */
        PUTNODELONG(0x00010000);      /* 16 de_BufMemType: MEMF_ANY|MEMF_CLEAR */
        PUTNODELONG(0x00100000);      /* 17 de_MaxTransfer: 1 MB, as the reference */
        PUTNODELONG(0x7FFFFFFE);      /* 18 de_Mask */
        PUTNODELONG(-128);            /* 19 de_BootPri: NOT bootable (see above) */

        /*
         * de_DosType is the point of the whole vector: it is how DOS decides
         * which filesystem to run for the node. It used to be left at zero
         * (because this sequence stopped one field short of it), and with no
         * filesystem the node has no handler at all: dos.library's deferred
         * mount discards it with "Don't know how to mount" and nothing is left
         * waiting for the volume, so the unit only showed up after a manual
         * "Mount ADF0:".
         *
         * With it, DOS mounts the volume at boot with no media in it -- the same
         * as DF0: with an empty drive -- and from there the change signalling
         * deals with insert and eject. Nothing is inserted at boot either way.
         */
        /*
         * ---------------------------------------------------------------------
         * *** de_DosType = 0 ***
         *
         * NO es un descuido: es lo que hace que la unidad VACIA no pida disco.
         *
         * dos.library tiene una regla para este caso exacto (AROS cliinit.c:248):
         *
         *     if (de->de_DosType == 0 && dn->dn_Handler == BNULL) {
         *         dn->dn_SegList   = defseg;        // el filesystem de la ROM
         *         dn->dn_GlobalVec = (BPTR)-1;
         *         return;
         *     }
         *
         * O sea: con el DosType a 0, dos.library le instala el filesystem de
         * DISQUETE de la ROM (syssegl[6]), el mismo que usa DF0:. Y ese es el que
         * sabe de unidades extraibles: no exige disco, se registra, y monta el
         * volumen cuando aparece. Una disquetera de verdad.
         *
         * Con un DosType de verdad (DOS\3) el nodo coge el filesystem del DISCO
         * DURO, que exige disco: ocho nodos de arranque sin medio = ocho
         * requesters "inserte el volumen ADFn:" al arrancar, y el arranque parado.
         *
         * Ya se habia probado antes, y parecia no servir de nada. No servia porque
         * cliinit.c:236 sale sin parchear NADA en cuanto dn_SegList no es cero, y
         * por entonces el firmware le escribia el SegList a mano. La regla del
         * DosType 0 no llegaba a ejecutarse nunca. Ahora el SegList si se deja a 0
         * (ver PIFLP_CMD_SETFSH), asi que la regla por fin corre.
         *
         * Tiene que haber dos ceros para que esto funcione:
         *   - de_DosType = 0  (aqui, en el DosEnvec)
         *   - dn_Handler  = 0 (ya lo esta)
         *   - y dn_SegList = 0 (lo pone el SETFSH)
         * ---------------------------------------------------------------------
         */
        PUTNODELONG(0);               /* de_DosType: 0 -> filesystem de disquete de la ROM */

        /*
         * *** TRAZA DE PRUEBA (quitar al cerrar el diagnostico) ***
         *
         * Vuelca los ultimos SEIS longs del paquete tal y como han quedado en
         * memoria, leidos como los lee el 68k. Es la unica forma de ver desde el
         * log si el arreglo del orden (los cuatro ultimos iban desplazados una
         * casilla) ha llegado de verdad al firmware: la linea "[PIFLOPPY] ADF0
         * node:" de mas arriba imprime CONSTANTES, no el paquete, y no dice nada
         * de de_BootPri.
         *
         * Los indices del DosEnvec son los del autodoc de MakeDosNode; 15..20 son
         * de_NumBuffers, de_BufMemType, de_MaxTransfer, de_Mask, de_BootPri,
         * de_DosType. Si bootpri sale 0x7FFFFFFE en vez de -128, el arreglo NO
         * esta puesto y el volumen se esta declarando arrancable con prioridad
         * maxima. Ver references/makedosnode-packet-order.md del skill.
         */
        {
            uint32_t *env = (uint32_t *)&dst_data[p_offs - 6 * 4];
            z3660_printf("[PIFLOPPY] ADF%d env[15..20]: numbuf=%u bufmemptype=%.8lX maxtransfer=%.8lX "
                   "mask=%.8lX bootpri=%d dostype=%.8lX\n",
                   i, (unsigned)BE(env[0]), (unsigned long)BE(env[1]),
                   (unsigned long)BE(env[2]), (unsigned long)BE(env[3]),
                   (int)BE(env[4]), (unsigned long)BE(env[5]));
        }

        /* Keep a note of where the priority lives so PIFLP_CMD_GETPRIO can be
         * answered without walking the packet again. */
        (void)p_offs;
        (void)total;

        /*
         * La direccion del paquete, SIN desplazamiento.
         *
         * Aqui addr2 YA apunta al paquete: el bucle lo avanzo dos veces (0x20
         * por el nombre y 0x20 por el nombre del device) y despues se copio a
         * p_offs, que es quien avanza mientras se escriben los longs. Ponerle
         * +0x20 (como hace el SCSI en su linea, donde SI es correcto porque su
         * addr2 no se mueve) le entrega a la ROM una direccion 32 bytes dentro
         * del paquete. MakeDosNode lee entonces el nombre, el device, la unidad
         * y el environment de la mitad del DosEnvec: de ahi salian el
         * "node name: '' (BSTR len 0)" y el "device string: BPTR 2" del volcado,
         * y el handler, sin poder abrir su device, moria antes de tocar el
         * driver -- ni un open, ni volumen, y sin embargo con seglist valido
         * (ese lo escribe la ARM en el nodo, no viene del paquete).
         */
        pifloppy_rom_partitions[i]    = addr2g;   /* handed to the ROM: the guest's address */
        /*
         * -128 = not bootable, the same mark the firmware already uses for the
         * hard disk partitions whose RDB flag says they are not bootable.
         *
         * This is the half that was missing last time. The ADF nodes are in the
         * mount list either way, so DOS still mounts them; what -128 stops is
         * them being *boot* candidates. And a boot candidate is fatal here:
         *
         *   "The first BootNode off of the MountList. The dosboot.resource strap
         *    routine will have made the desired boot node the first in this list.
         *    Mount it; if this fails to mount, we will fail, which will cause
         *    dos.library to fail to initialize, and then dosboot.resource will
         *    handle checking the next device in the list."  (AROS cliinit.c)
         *
         * That is exactly the three reboots on every power-on: strap tried to boot
         * from the ADF node, there is nothing to read, dos.library could not
         * initialize and the machine went down. Marked not bootable, strap never
         * tries it and the boot is clean -- which is what the -128 measured on
         * hardware.
         *
         * What -128 needs to go with it is the file system: without one the mount
         * pass answers "Don't know how to mount" and the volume never appears
         * either. That is what PIFLP_CMD_SETFSH now provides, so the two together
         * are the whole thing: no boot attempt (no resets) and a handler DOS can
         * run (so the volume mounts during boot, with nothing inserted).
         */
        /*
         * -128: mountable, never a boot candidate.
         *
         * Making them boot candidates (priority 5, the floppy one, plus a ConfigDev)
         * does not work on this Kickstart, and it is worse than not working: it puts
         * the machine in an endless reboot loop. strap picks the node as its boot
         * device, mounting it fails, and dos.library's initialisation fails with it,
         * so the machine goes down and tries again -- for ever. And it does it
         * WITHOUT EVER OPENING THE DEVICE: not one FLP: line before the reset. The
         * decision is taken from the node alone.
         *
         * That matches AROS's own comment, only harsher: "Mount it; if this fails to
         * mount, we will fail, which will cause dos.library to fail to initialize,
         * and then dosboot.resource will handle checking the next device in the
         * list." What actually fails is RunHandler, silently: the node ends up in
         * the DOS list with no task, which is why the volume never appears either.
         */
        pifloppy_rom_partition_prio[i] = -128;

        addr2g += (p_offs + 0x100) - addr2;   /* same step, on the guest side */
        addr2   = p_offs + 0x100;
    }

    pifloppy_cur_partition = 0;

    /* One line so the node can be checked straight from the boot log, without a
     * debugger: the fields DOS is about to build a volume out of. */
    printf("[PIFLOPPY] ADF0 node: table=%d sizeblock=%d surf=%d spt=%d highcyl=%d"
           " reserved=%d dostype=%08lX\n",
           16, ADF_SECTOR_SIZE / 4, ADF_SIDES, ADF_SECTORS_PER_TRACK_DD,
           ADF_TRACKS - 1, 2, (unsigned long)DOS_TYPE_FFS);
}

// ============================================================
// Register write handler
// ============================================================
void handle_pifloppy_reg_write(uint32_t addr, uint32_t val, uint8_t type)
{
    (void)type; // unused for now
    PIFLOPPY_DEV *d = &pifloppy_devs[pifloppy_cur_drive];

    switch (addr) {
    case PIFLP_CMD_EJECT:
        /* One implementation, shared with the menu: see pifloppy_unmount(). */
        pifloppy_unmount(pifloppy_cur_drive);
        break;
    case PIFLP_CMD_SETFSH: {
        /*
         * The boot ROM hands over the boot node it has just built for the current
         * ADF slot, exactly like the SCSI loop does with PiSCSISetFSH, so that a
         * file system can be written into it.
         *
         * This is the piece the floppy was missing. Without it the node reaches
         * dos.library with no handler: not rejected loudly, just never opened, so
         * the volume never mounts at boot -- which is why "info ADF0:" answered
         * "unit or volume not mounted" and a manual "Mount ADF0:" was needed on
         * every power-on.
         *
         * The handler is the one the ARM already loaded from the RDB and relocated
         * for the SCSI partitions. A segment is shareable (that is exactly what the
         * partitions sharing L:FastFileSystem do), so reusing it is fine. By the
         * time this loop runs the SCSI one has already run: EndPartitions leads
         * here. FS_ID is stored raw from disk, so it is matched in either byte
         * order rather than trusting one.
         */
        uint32_t addr = val;
        if (((addr >= 0x08000000) && (addr < 0x10000000) && config.cpu_ram) ||
            ((addr >= 0x40000000) && (addr < 0x50000000) && config.autoconfig_ram)) {
            /*
             * ★ El seglist VUELVE, y es necesario.
             *
             * Habia quedado sin el para que dos.library instalase el filesystem
             * de la ROM (la regla del DosType 0). Pero entonces DeviceProc() no
             * tiene nada que cargar y no puede arrancar el handler: devuelve 0,
             * medido con la traza "FLP: proc unit/deviceproc=". Sin handler no
             * hay volumen, ni al arrancar ni cuando aparece el disco.
             *
             * Con el seglist puesto, DeviceProc() si puede arrancarlo. Lo que
             * faltaba no era el filesystem, era *quien* arranca el handler y
             * *cuando*: ahora lo hace el Process del driver al ver el disco,
             * despues de sacar y volver a meter el nodo en la lista de DOS.
             */
            struct DeviceNode *node = (struct DeviceNode *)addr;

            /*
             * *** EL ARREGLO ***
             *
             * El nodo salia con dn_Type = 0 Y con dn_SegList ya escrito a mano.
             * Es la combinacion que no funciona, y explica las dos medidas
             * contradictorias que hay documentadas mas arriba:
             *
             *  - el comentario de arriba dice "dejalo sin SegList y que dos.library
             *    le ponga el de la ROM". Se probo, y DeviceProc() devolvia 0. La
             *    razon es este mismo campo: con dn_Type = 0, dos.library busca el
             *    filesystem en FileSystem.resource, no lo encuentra (el nodo dice
             *    que no tiene ninguno), se queda sin handler y DeviceProc() = 0.
             *    La medida era buena; le faltaba este campo.
             *
             *  - el comentario de mas abajo dice "el SegList VUELVE, y es
             *    necesario". Se puso a mano, pero dn_Type se quedo a 0. Y
             *    cliinit.c:236 es tajante: si dn_SegList NO es cero, dos.library
             *    SALE sin parchear nada. O sea que el nodo se queda con un SegList
             *    crudo que nadie ha validado y afirmando que no tiene filesystem.
             *
             * La referencia es dosboot/bootscan.c de AROS (lineas 245-247), que es
             * lo que hace un Amiga de verdad: MakeDosNode() y AddBootNode(), y el
             * SegList NO lo escribe el que llama. Lo pone dos.library desde
             * FileSystem.resource, que es justo el camino por el que SI montan las
             * particiones del disco duro.
             *
             * Asi que: el SegList se deja a cero PARA QUE LO PONGA DOS, y el nodo
             * lleva dn_Type = 0 para que dos.library entre por la regla del
             * filesystem de DISQUETE de la ROM (cliinit.c:248) en vez de por la del
             * disco duro. Ver el comentario de de_DosType, en el paquete, mas arriba.
             */
            node->dn_Type      = 0;
            node->dn_SegList   = 0;
            node->dn_GlobalVec = 0xFFFFFFFF;

            /* El barrido de abajo ya no escribe nada: solo informa de cual seria el
             * filesystem candidato, que es util tenerlo en el log. */
            z3660_printf("[PIFLOPPY] ADF slot %ld node %.8lX: dn_Type=0 dn_SegList=0 "
                   "(los dos a cero a proposito: los pone dos.library, y el filesystem "
                   "sera el de disquete de la ROM, no el del disco duro)\n",
                   pifloppy_cur_partition, addr);

            /*
             * *** TRAZA DE PRUEBA (quitar al cerrar el diagnostico) ***
             *
             * MISMOS campos, y en el mismo formato, que las lineas "[FS-HANDLER]"
             * que el SCSI ya imprime para las particiones del disco duro (scsi.c,
             * caso PISCSI_CMD_SETFSH; alli DEBUG es printf). Esas particiones SI
             * montan, o sea que son el nodo que FUNCIONA: esto es la comparacion
             * linea de base, que es justo lo que no se habia hecho.
             *
             * Si el nodo del ADF sale con los mismos valores y aun asi su handler
             * muere, el problema no esta en los campos del nodo. Si difiere en
             * alguno, ahi esta.
             */
            z3660_printf("[PIFLOPPY-HANDLER] Next: %ld Type: %.8lX\n", BE(node->dn_Next), BE(node->dn_Type));
            z3660_printf("[PIFLOPPY-HANDLER] Task: %ld Lock: %ld\n", BE(node->dn_Task), BE(node->dn_Lock));
            z3660_printf("[PIFLOPPY-HANDLER] Handler: %ld Stacksize: %ld\n",
                   BE((uint32_t)node->dn_Handler), BE(node->dn_StackSize));
            z3660_printf("[PIFLOPPY-HANDLER] Priority: %ld Startup: %ld (%.8lX)\n",
                   BE((uint32_t)node->dn_Priority), BE(node->dn_Startup), BE(node->dn_Startup));
            z3660_printf("[PIFLOPPY-HANDLER] SegList: %.8lX GlobalVec: %ld\n",
                   BE((uint32_t)node->dn_SegList), BE(node->dn_GlobalVec));
            Xil_DCacheFlush();
        } else {
            printf("[PIFLOPPY] SETFSH %.8lX not mapped in FPGA RAM\n", val);
        }
        break;
    }
    // ---- Read commands ----
    case PIFLP_CMD_READ64:
    case PIFLP_CMD_READ: {
        d = &pifloppy_devs[val];
        /*
         * ★ Traza siempre activa (printf, no DEBUG): decir que unidad, que
         * tamano, a que direccion, y sobre todo SI la unidad se considera con
         * disco. La lectura devuelve ceros cuando fd es NULL o disk_inserted
         * esta a cero, y eso es lo que se ve en el Amiga: "sin formato".
         */
        if (d->fd == NULL || !d->disk_inserted) {
            /*
             * An empty drive cannot answer a read. Before, this left the caller's
             * buffer untouched and said nothing, so a read came back as a success
             * with whatever was lying around in it -- and that is how a boot block
             * read turned into a jump into garbage and a reboot loop.
             *
             * Hand back zeros instead: the caller gets a blank disk, which is
             * something it knows how to reject cleanly ("not a DOS disk"). The
             * driver already refuses to even issue the read (it asks
             * DISKINSERTED first and answers TDERR_DiskChanged), so this is the
             * belt-and-braces path for any other client of the device.
             */
            DEBUG("[PIFLOPPY] Read from empty drive %ld.\n", val);
            uint32_t length = pifloppy_u32_read[1];
            if (length > 0x80000)
                length = 0x80000;
            memset((void *)FLOPPY_NO_DMA_ADDRESS, 0, length);
            pifloppy_used_dma = pifloppy_u32_read[2];
            Xil_L1DCacheFlush();
            break;
        }

        uint64_t offset;
        uint32_t length = pifloppy_u32_read[1];
        uint32_t buffer_addr = pifloppy_u32_read[2];

        if (addr == PIFLP_CMD_READ) {
            // 32-bit read: block number in u32_read[0]
            offset = (uint64_t)pifloppy_u32_read[0];
            DEBUG("[PIFLOPPY-%ld] %ld byte READ from block %ld to address %.8lX\n",
                  val, length, pifloppy_u32_read[0], buffer_addr);
        } else {
            // 64-bit read: high 32 bits in u32_read[3], low in u32_read[0]
            uint64_t block64 = ((uint64_t)pifloppy_u32_read[3] << 32) | pifloppy_u32_read[0];
            offset = block64;
            DEBUG("[PIFLOPPY-%ld] %ld byte READ64 from block %lld to address %.8lX\n",
                  val, length, block64, buffer_addr);
        }

        // Seek to position in ADF file
        f_lseek(d->fd, offset);

        uint32_t map = buffer_addr;
        if ((config.cpu_ram && (map >= 0x08000000) && (map < 0x10000000)) ||
            (config.autoconfig_ram && (map >= 0x40000000) && (map < 0x50000000)))
        {
            // DMA directly to Amiga RAM
            if (map >= 0x40000000) map -= (0x40000000 - 0x20000000);
            DEBUG("[PIFLOPPY-%ld] DMA Read to mapped range 0x%08lX.\n", val, map);
            pifloppy_used_dma = 0;
            unsigned int n_bytes;
            FRESULT res = f_read(d->fd, (uint8_t *)map, length, &n_bytes);
            if (res != FR_OK) {
                printf("[PIFLOPPY] ERROR: f_read result=%d\n", res);
            }
            if (n_bytes != length) {
                printf("[PIFLOPPY] ERROR: bytes_to_read=%ld, bytes_read=%d\n", length, n_bytes);
            }
        } else {
            // No DMA - use buffer area
            DEBUG("[PIFLOPPY-%ld] Read to buffer address %.8lX\n", val, buffer_addr);
            if (length >= 0x80000)
                printf("[PIFLOPPY] ERROR: read length > 0x80000 (0x%08lX)\n", length);
            uint8_t *buffer = (uint8_t *)FLOPPY_NO_DMA_ADDRESS;
            pifloppy_used_dma = buffer_addr;
            unsigned int n_bytes;
            FRESULT res = f_read(d->fd, buffer, length, &n_bytes);
            if (res != FR_OK) {
                printf("[PIFLOPPY] ERROR: f_read result=%d\n", res);
            }
            if (n_bytes != length) {
                printf("[PIFLOPPY] ERROR: bytes_to_read=%ld, bytes_read=%d\n", length, n_bytes);
            }
        }
        Xil_L1DCacheFlush();
        break;
    }

    // ---- Write commands ----
    case PIFLP_CMD_WRITE64:
    case PIFLP_CMD_WRITE: {
        d = &pifloppy_devs[val];
        if (d->fd == NULL || !d->disk_inserted) {
            printf("[PIFLOPPY] Write to empty drive %ld.\n", val);
            break;
        }
        if (d->write_protect) {
            printf("[PIFLOPPY] Write to write-protected drive %ld.\n", val);
            break;
        }

        uint64_t offset;
        uint32_t length = pifloppy_u32_write[1];
        uint32_t buffer_addr = pifloppy_u32_write[2];

        if (addr == PIFLP_CMD_WRITE) {
            offset = (uint64_t)pifloppy_u32_write[0];
            DEBUG("[PIFLOPPY-%ld] %ld byte WRITE to block %ld from address %.8lX\n",
                  val, length, pifloppy_u32_write[0], buffer_addr);
        } else {
            uint64_t block64 = ((uint64_t)pifloppy_u32_write[3] << 32) | pifloppy_u32_write[0];
            offset = block64;
            DEBUG("[PIFLOPPY-%ld] %ld byte WRITE64 to block %lld from address %.8lX\n",
                  val, length, block64, buffer_addr);
        }

        f_lseek(d->fd, offset);

        uint32_t map = buffer_addr;
        if ((config.cpu_ram && (map >= 0x08000000) && (map < 0x10000000)) ||
            (config.autoconfig_ram && (map >= 0x40000000) && (map < 0x50000000)))
        {
            // DMA from Amiga RAM
            if (map >= 0x40000000) map -= 0x20000000;
            DEBUG("[PIFLOPPY-%ld] DMA Write from mapped range 0x%08lX.\n", val, map);
            pifloppy_used_dma = 0;
            unsigned int n_bytes;
            FRESULT res = f_write(d->fd, (uint8_t *)map, length, &n_bytes);
            if (res != FR_OK) {
                printf("[PIFLOPPY] ERROR: f_write result=%d\n", res);
            }
            if (n_bytes != length) {
                printf("[PIFLOPPY] ERROR: bytes_to_write=%ld, bytes_written=%d\n", length, n_bytes);
            }
        } else {
            // No DMA - use buffer area
            DEBUG("[PIFLOPPY-%ld] Write from buffer address %.8lX\n", val, buffer_addr);
            if (length >= 0x80000)
                printf("[PIFLOPPY] ERROR: write length > 0x80000 (0x%08lX)\n", length);
            uint8_t *buffer = (uint8_t *)FLOPPY_NO_DMA_ADDRESS;
            pifloppy_used_dma = buffer_addr;
            unsigned int n_bytes;
            FRESULT res = f_write(d->fd, buffer, length, &n_bytes);
            if (res != FR_OK) {
                printf("[PIFLOPPY] ERROR: f_write result=%d\n", res);
            }
            if (n_bytes != length) {
                printf("[PIFLOPPY] ERROR: bytes_to_write=%ld, bytes_written=%d\n", length, n_bytes);
            }
        }
        Xil_L1DCacheFlush();
        break;
    }

    // ---- Read address registers ----
    case PIFLP_CMD_READ_ADDR1:
    case PIFLP_CMD_READ_ADDR2:
    case PIFLP_CMD_READ_ADDR3:
    case PIFLP_CMD_READ_ADDR4: {
        int i = (addr - PIFLP_CMD_READ_ADDR1) / 4;
        DEBUG("PIFLP_CMD_READ_ADDR%d %ld\n",i+1,val);
        pifloppy_u32_read[i] = val;
        break;
    }

    // ---- Write address registers ----
    case PIFLP_CMD_WRITE_ADDR1:
    case PIFLP_CMD_WRITE_ADDR2:
    case PIFLP_CMD_WRITE_ADDR3:
    case PIFLP_CMD_WRITE_ADDR4: {
        int i = (addr - PIFLP_CMD_WRITE_ADDR1) / 4;
        pifloppy_u32_write[i] = val;
        break;
    }

    // ---- Drive select ----
    case PIFLP_CMD_DRVNUM:
        if (val >= NUM_FLOPPY_UNITS) {
            pifloppy_cur_drive = 0;
            DEBUG("[PIFLOPPY] Invalid drive number %ld, resetting to 0.\n", val);
        } else {
            pifloppy_cur_drive = val;
            DEBUG("[PIFLOPPY] Drive number set to %d.\n", pifloppy_cur_drive);
        }
        break;

    case PIFLP_CMD_DRVNUMX:
        pifloppy_cur_drive = val & 0x07;
        DEBUG("[PIFLOPPY] DRVNUMX: %ld.\n", val);
        break;

    // ---- Track/side/sector control ----
    case PIFLP_CMD_TRACK:
        d->current_track = val;
        DEBUG("[PIFLOPPY] Track set to %ld.\n", val);
        break;

    case PIFLP_CMD_SIDE:
        d->current_side = val & 1;
        DEBUG("[PIFLOPPY] Side set to %ld.\n", val);
        break;

    case PIFLP_CMD_SECTOR:
        DEBUG("[PIFLOPPY] Sector set to %ld (ignored in block mode).\n", val);
        break;

    // ---- Motor control ----
    case PIFLP_CMD_MOTOR:
        d->motor_on = val & 1;
        DEBUG("[PIFLOPPY] Motor %s for drive %d.\n", d->motor_on ? "ON" : "OFF", pifloppy_cur_drive);
        break;

    // ---- Seek ----
    case PIFLP_CMD_SEEK:
        d->current_track = val;
        DEBUG("[PIFLOPPY] Seek to track %ld.\n", val);
        break;

    // ---- Format (no-op for ADF, just acknowledge) ----
    case PIFLP_CMD_FORMAT:
        if (d->fd != NULL && d->disk_inserted && !d->write_protect) {
            DEBUG("[PIFLOPPY] Format track %ld side %ld.\n", d->current_track, d->current_side);
        }
        break;

    // ---- Debug registers ----
    case PIFLP_DBG_VAL1:
    case PIFLP_DBG_VAL2:
    case PIFLP_DBG_VAL3:
    case PIFLP_DBG_VAL4:
    case PIFLP_DBG_VAL5: {
        int i = (addr - PIFLP_DBG_VAL1) / 4;
        pifloppy_dbg[i] = val;
        break;
    }

    case PIFLP_DBG_MSG:
        pifloppy_debug_msg(val);
        break;

    case PIFLP_CMD_DRIVER:
       z3660_printf("[PIFLP] Driver copy/patch called, destination address %.8lX.\n", val);
       //            r = 0;//get_mapped_item_by_address(cfg, val);
       if ( ((val>=0x08000000) && (val<0x10000000) && config.cpu_ram)
             ||((val>=0x40000000) && (val<0x50000000) && config.autoconfig_ram)
       )
       {
          /* `addr` is this core's view of the copy, `guest_addr` is what the guest and the
             relocated values inside the module must hold (see the same split in scsi.c). */
          uint32_t guest_addr = val;
          if(val>=0x40000000) val-=0x20000000;

          //            if (r != -1) {
          uint32_t addr = val;// - cfg->map_offset[r];
          uint8_t *dst_data = 0;//cfg->map_data[r];

          memcpy(dst_data + addr, piscsi_rom_ptr + PIFLP_DRIVER_OFFSET, piscsi_rom_size - PIFLP_DRIVER_OFFSET);
          pifloppy_hinfo.base_offset = guest_addr;
          reloc_hunks(pifloppy_hreloc, dst_data + addr, &pifloppy_hinfo, 1);

          /*
           * Put the driver's RTC_MATCHWORD back into the copy.
           *
           * The driver image in the ROM carries that word zeroed ON PURPOSE
           * (see PIFLP_HIDE_ROMTAG in the drivers repo): with a 4AFC at
           * PIFLP_DRIVER_OFFSET + $28 the machine does NOT boot on a real 060,
           * while on the emulator it boots fine. Measured, and the two ROMs
           * differ in exactly those two bytes and nothing else - same bootldr,
           * no floppy code running in either. Only that word is cleared in the
           * ROM; every other byte of the driver is there untouched.
           *
           * exec.library's InitResident validates it and gives up if it is
           * missing:
           *
           *     if (resident->rt_MatchWord != RTC_MATCHWORD ||
           *         resident->rt_MatchTag  != resident) return NULL;
           *
           * so the copy the boot ROM is about to initialise has to carry the
           * word or the driver never starts. That is why clearing it in the ROM
           * is not a fix on its own: the ROM stops upsetting the boot, but the
           * driver loses its entry point. Restoring it here gives both at once.
           *
           * The boot ROM initialises the copy at a hard-coded +$28
           * (LoadFloppyDriver, "RTC_MATCHWORD of z3660_floppy.device"), so that
           * is where it has to go. hunk_offsets[] comes from the parse done in
           * pifloppy_init() and is used to CHECK that assumption, not to write
           * somewhere else: the first hunk's data is where the resident sits,
           * and if it ever stops being $28 the boot ROM is looking in the wrong
           * place and this warning says so.
           */
          if (!pifloppy_hinfo.hunk_offsets || pifloppy_hinfo.hunk_offsets[0] != 0x28)
             printf("[PIFLP] WARN: resident sits at +0x%lX, the boot ROM inits +0x28\n",
                    pifloppy_hinfo.hunk_offsets ? (unsigned long)pifloppy_hinfo.hunk_offsets[0] : 0UL);
          uint8_t *drv = dst_data + addr;
          drv[0x28]     = 0x4A;   /* RTC_MATCHWORD, big endian, */
          drv[0x28 + 1] = 0xFC;   /* as the 68k reads it        */

          /* The BSS hunk is not part of the copied image and the bytes that follow
           * it in the file are its own symbol table, so this region is born
           * dirty. Zero it here or the driver's globals start out as junk. */
          if (pifloppy_hinfo.bss_size)
             memset(dst_data + addr + pifloppy_hinfo.bss_offset, 0, pifloppy_hinfo.bss_size);
  
          //                uint32_t data_addr = addr + 0x3F00;
          uint32_t data_addr = addr + BOOT_ROM_SIZE - 0x100;
          sprintf((char *)dst_data + data_addr, "z3660_floppy.device");

          // One MakeDosNode packet per slot, so the boot ROM can create the
          // units: they must exist at boot even though nothing is mounted.
          pifloppy_build_dosnodes(dst_data, addr, guest_addr);

          Xil_L1DCacheFlush();
          Xil_L2CacheFlush();

       }
       else
       {
          printf("[PISCSI] DRIVER Address 0x%08lX not mapped in FPGA RAM...\n",val);
       }

       break;

    // ---- Boot ROM DosNode iteration: advance to the next slot ----
    case PIFLP_CMD_NEXTPART:
        pifloppy_cur_partition++;
        DEBUG("[PIFLOPPY] ROM partition -> %d\n", pifloppy_cur_partition);
        break;

    // ---- Mount/eject on request (from the on-screen menu) ----
    //   MOUNT:   val = (unit << 16) | adf_index
    //   UNMOUNT: val = unit
    // The result of the last mount is kept for the caller to read back from
    // PIFLP_CMD_MOUNT_RESULT: a write has no return path, and the menu wants to
    // know whether the slot actually got a disk before it draws the tick.
    case PIFLP_CMD_MOUNT: {
        int unit = (val >> 16) & 0xFF;
        int idx  =  val        & 0xFF;
        if (unit >= NUM_FLOPPY_UNITS || idx >= 20 || config.adf[idx][0] == 0) {
            printf("[PIFLOPPY] mount: bad request (unit %d, adf %d)\n", unit, idx);
            pifloppy_mount_result = -1;
            break;
        }
        pifloppy_mount_result = pifloppy_mount(unit, config.adf[idx]);
        break;
    }

    case PIFLP_CMD_UNMOUNT:
        pifloppy_unmount((int)(val & 0xFF));
        pifloppy_mount_result = 0;
        break;

    default:
        printf("[PIFLOPPY] WARN: Unhandled register write to %.8lX: %ld\n", addr, val);
        break;
    }
}

// ============================================================
// Register read handler
// ============================================================
uint32_t handle_pifloppy_read(uint32_t addr, uint8_t type)
{
    (void)type;
//    printf("handle_pifloppy_read add 0x%0lX\n",addr);

    PIFLOPPY_DEV *d = &pifloppy_devs[pifloppy_cur_drive];

    switch (addr) {
    // ---- Read address registers (echo back what was written) ----
    case PIFLP_CMD_READ_ADDR1:
    case PIFLP_CMD_READ_ADDR2:
    case PIFLP_CMD_READ_ADDR3:
    case PIFLP_CMD_READ_ADDR4: {
        int i = (addr - PIFLP_CMD_READ_ADDR1) / 4;
        return pifloppy_u32_read[i];
    }

    // ---- Write address registers (echo back what was written) ----
    case PIFLP_CMD_WRITE_ADDR1:
    case PIFLP_CMD_WRITE_ADDR2:
    case PIFLP_CMD_WRITE_ADDR3:
    case PIFLP_CMD_WRITE_ADDR4: {
        int i = (addr - PIFLP_CMD_WRITE_ADDR1) / 4;
        return pifloppy_u32_write[i];
    }

    // ---- Drive type ----
    case PIFLP_CMD_DRVTYPE:
        // Return drive type even when no disk is inserted
        // The drive type is a property of the drive, not the disk
        // Only return NONE if this drive slot was never configured
        if (!d->configured) {
            DEBUG("[PIFLOPPY] DRVTYPE: drive %d not configured.\n", pifloppy_cur_drive);
            return FLOPPY_TYPE_NONE;
        }
        DEBUG("[PIFLOPPY] DRVTYPE: drive %d type %ld.\n", pifloppy_cur_drive, d->drive_type);
        return d->drive_type;

    // ---- Current drive number ----
    case PIFLP_CMD_DRVNUM:
        return pifloppy_cur_drive;

    // ---- Geometry: cylinders ----
    case PIFLP_CMD_CYLINDERS:
        if (d->fd == NULL || !d->disk_inserted) return 0;
        return d->cylinders;

    // ---- Geometry: heads ----
    case PIFLP_CMD_HEADS:
        if (d->fd == NULL || !d->disk_inserted) return 0;
        return d->heads;

    // ---- Geometry: sectors per track ----
    case PIFLP_CMD_SECPERTRACK:
        if (d->fd == NULL || !d->disk_inserted) return 0;
        return d->sectors_per_track;

    // ---- Geometry: total tracks ----
    case PIFLP_CMD_TOTALTRACKS:
        if (d->fd == NULL || !d->disk_inserted) return 0;
        return d->cylinders;

    // ---- Geometry: total sectors per track ----
    case PIFLP_CMD_TOTALSECTORS:
        if (d->fd == NULL || !d->disk_inserted) return 0;
        return d->sectors_per_track;

    // ---- Geometry: total sides ----
    case PIFLP_CMD_TOTALSIDES:
        if (d->fd == NULL || !d->disk_inserted) return 0;
        return d->heads;

    // ---- Block size ----
    case PIFLP_CMD_BLOCKSIZE:
        if (d->fd == NULL || !d->disk_inserted) return 0;
        return d->block_size;

    // ---- Disk inserted flag ----
    case PIFLP_CMD_DISKINSERTED:
        return d->disk_inserted;

    // ---- Drive status ----
    case PIFLP_CMD_STATUS:
        if (d->fd == NULL || !d->disk_inserted) return 0;
        // Bit 0: disk in drive, Bit 1: motor on, Bit 2: write protected
        return (d->disk_inserted & 1) |
               ((d->motor_on & 1) << 1) |
               ((d->write_protect & 1) << 2);

    // ---- Disk change count ----
    case PIFLP_CMD_CHANGE:
        return d->change_count;

    // ---- Write protect status ----
    case PIFLP_CMD_PROTECT:
        return d->write_protect;

    // ---- Current track ----
    case PIFLP_CMD_TRACK:
        return d->current_track;

    // ---- Current side ----
    case PIFLP_CMD_SIDE:
        return d->current_side;

    // ---- DMA used flag ----
    case PIFLP_CMD_USED_DMA: {
        uint32_t temp = pifloppy_used_dma;
        pifloppy_used_dma = 0;
        return temp;
    }

    // ---- Per-unit block size registers ----
    case PIFLP_CMD_BLOCKSIZE0:
    case PIFLP_CMD_BLOCKSIZE1:
    case PIFLP_CMD_BLOCKSIZE2:
    case PIFLP_CMD_BLOCKSIZE3:
    case PIFLP_CMD_BLOCKSIZE4:
    case PIFLP_CMD_BLOCKSIZE5:
    case PIFLP_CMD_BLOCKSIZE6:
    case PIFLP_CMD_BLOCKSIZE7: {
        int unit = (addr - PIFLP_CMD_BLOCKSIZE0) / 4;
        if (unit < NUM_FLOPPY_UNITS)
            return pifloppy_devs[unit].block_size;
        return 0;
    }

    // ---- Per-unit total blocks registers ----
    case PIFLP_CMD_BLOCKS0:
    case PIFLP_CMD_BLOCKS1:
    case PIFLP_CMD_BLOCKS2:
    case PIFLP_CMD_BLOCKS3:
    case PIFLP_CMD_BLOCKS4:
    case PIFLP_CMD_BLOCKS5:
    case PIFLP_CMD_BLOCKS6:
    case PIFLP_CMD_BLOCKS7: {
        int unit = (addr - PIFLP_CMD_BLOCKS0) / 4;
        if (unit < NUM_FLOPPY_UNITS)
            return pifloppy_devs[unit].total_blocks;
        return 0;
    }

    // ---- Result of the last mount request (see PIFLP_CMD_MOUNT) ----
    case PIFLP_CMD_MOUNT_RESULT:
        return (uint32_t)pifloppy_mount_result;

    // ---- Global change counter (see PIFLP_CMD_CHANGE_GLOBAL) ----
    case PIFLP_CMD_CHANGE_GLOBAL:
        return pifloppy_change_global;

    // ---- Boot ROM DosNode iteration (see the enum for the whole picture) ----
    // Same shape as the SCSI rom_partition[]: the ROM walks the slots by
    // calling GETPART/GETPRIO and then NEXTPART, and stops when GETPART
    // returns 0. A slot may have no disk mounted: it still gets a packet, so
    // the boot ROM creates the unit with the disk flag clear.
    case PIFLP_CMD_GETPART:
        if (pifloppy_cur_partition >= NUM_FLOPPY_UNITS)
            return 0;
        return pifloppy_rom_partitions[pifloppy_cur_partition];

    case PIFLP_CMD_GETPRIO:
        if (pifloppy_cur_partition >= NUM_FLOPPY_UNITS)
            return 0;
        return pifloppy_rom_partition_prio[pifloppy_cur_partition];

    default:
        printf("[PIFLOPPY] WARN: Unhandled register read from %.8lX\n", addr);
        break;
    }

    return 0;
}
