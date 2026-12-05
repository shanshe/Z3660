// SPDX-License-Identifier: MIT
//
// z3660_floppy.device - AmigaOS trackdisk-compatible driver
// Reads/writes .ADF disk image files via Z3660 FPGA registers
//
// Based on z3660_scsi.device pattern
// Implements trackdisk.device commands for floppy disk access
// through ADF image files stored on the ARM side of the Z3660

#include <exec/resident.h>
#include <exec/errors.h>
#include <exec/memory.h>
#include <exec/lists.h>
#include <exec/alerts.h>
#include <exec/tasks.h>
#include <exec/io.h>
#include <exec/execbase.h>
#include "debug.h"

#include <libraries/expansion.h>
#include <libraries/expansionbase.h>

#include <devices/trackdisk.h>
#include <devices/timer.h>

#include <dos/filehandler.h>

#include <proto/exec.h>
#include <proto/expansion.h>
#include <proto/dos.h>
#include <dos/dostags.h>        /* NP_Entry y demas etiquetas de CreateNewProc() */
#include <proto/expansion.h>     /* AddBootNode() */
#include <clib/alib_protos.h>   /* CreateTask() -- declared here, not in proto/exec.h */

void WaitTOF(void);

#include "newstyle.h"

#include "z3660_floppy_enums.h"
#include <stdint.h>
#include <string.h>

#include "z3660_floppy.h"

#pragma pack(4)

struct pifloppy_base {
    struct Device* pi_dev;
    struct pifloppy_unit {
        struct Unit unit;
        uint32_t regs_ptr;

        uint8_t enabled;
        uint8_t present;
        uint8_t valid;
        uint8_t read_only;
        uint8_t motor;
        uint8_t unit_num;
        uint16_t h, s;
        uint32_t c;

        uint32_t change_num;
        /* Set when the media changes, cleared by the next CMD_UPDATE. That is
         * the flag CMD_UPDATE reports through TDERR_DiskChanged ("no disk in the
         * drive"), which is how the filesystem handler notices it is not
         * looking at the disk it had. */
        uint8_t change_pending;
        /* Interrupt handed to us by the obsolete TD_REMOVE (io_Data is a
         * struct Interrupt *), Cause()d on every media change. */
        struct Interrupt *change_int_obsolete;
        uint8_t disk_type;      // FLOPPY_TYPE_DD or FLOPPY_TYPE_HD
        uint8_t disk_inserted;  // 1 if ADF is loaded
        uint32_t block_size;   // 512 for DD, 512 for HD
        uint32_t total_blocks;  // 1760 for DD, 3520 for HD
        struct List change_int;  // List of change interrupts
    } units[NUM_FLOPPY_UNITS];
};

struct ExecBase *SysBase;

/*
 * Base de dos.library, solo para DeviceProc().
 *
 * Se abre en init_device y se queda abierta. Hace falta porque las macros de
 * <proto/dos.h> llaman a traves de DOSBase, igual que las de <proto/exec.h>
 * llaman a traves de SysBase.
 */
struct DosLibrary *DOSBase;

/*
 * SysBase lives at the fixed address 0x4. GCC models the deref as indexing an
 * array of size zero and flags a false -Warray-bounds, so silence it locally.
 */
static inline struct ExecBase *getSysbase(void)
{
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Warray-bounds"
   struct ExecBase *sb = *(struct ExecBase **)4L;
#pragma GCC diagnostic pop
   return sb;
}

#define WRITELONG(cmd, val) *(volatile uint32_t *)((uint32_t)(Z3660_REGS + PIFLOPPY_OFFSET + (cmd))) = (val);
#define READLONG(cmd, var) var = *(volatile uint32_t *)((uint32_t)(Z3660_REGS + PIFLOPPY_OFFSET + (cmd)));

#define WRITE_CMD(COMMAND,UNIT,DATA,LEN)  do{               \
            ULONG len2=LEN;                                 \
            CachePreDMA((APTR)(DATA),&len2,0);              \
            WRITELONG(COMMAND, UNIT);                       \
            CachePostDMA((APTR)(DATA),&len2,0);             \
            }while(0)

asm("romtag:                                \n"
    "       dc.w    "XSTR(RTC_MATCHWORD)"   \n"
    "       dc.l    romtag                  \n"
    "       dc.l    endcode                 \n"
    "       dc.b    "XSTR(RTF_AUTOINIT)"    \n"
    "       dc.b    "XSTR(DEVICE_VERSION)"  \n"
    "       dc.b    "XSTR(NT_DEVICE)"       \n"
    "       dc.b    "XSTR(DEVICE_PRIORITY)" \n"
    "       dc.l    _device_name            \n"
    "       dc.l    _device_id_string       \n"
    "       dc.l    _auto_init_tables       \n"
    "endcode:                               \n");

int __attribute__((no_reorder)) _start()
{
    return -1;
}

char device_name[] = DEVICE_NAME;
char device_id_string[] = DEVICE_ID_STRING;

uint8_t pifloppy_perform_io(struct pifloppy_unit *u, struct IORequest *io);
uint8_t pifloppy_rw(struct pifloppy_unit *u, struct IORequest *io);
void pifloppy_cause_change_int(struct pifloppy_unit *u);

/*
 * KPrintF is the raw kernel printf: it must not be called this early in the
 * boot, while dos.library is still being brought up (the boot ROM calls our
 * InitResident before the system is usable). The SCSI driver has these off for
 * that reason; leaving them on here is what took the Amiga down when the boot
 * ROM started initialising the floppy driver.
 */
#define debug(...)
#define debug_z3660(...)

struct pifloppy_base *dev_base = NULL;
ULONG Z3660_REGS = 0;

/* ============================================================
 * Debug to the ARM console (REG_ZZ_DEBUG)
 * ============================================================
 *
 * The Amiga writes the ADDRESS of a NUL-terminated string into REG_ZZ_DEBUG and
 * the ARM prints it on its console; the magic value first opens the channel.
 * Same arrangement ZTop uses (see ZTop/ZTop.c, "the only debug channel that
 * survives the hard_reboot"). It matters here because KPrintF is not an option
 * this early in the boot and a disk log would not survive a reset.
 *
 * Enabled only with DEBUG_FLP_DSTR: the call sites stay in the code as no-ops so
 * they are ready to switch on by flipping the define.
 */
/*
 * Debug del driver a la consola del ARM. Se deja apagado: en cuanto el aviso de
 * cambio funciono, la traza por comando llenaba el log de decenas de lineas con
 * solo leer un disco. Los puntos de llamada siguen en el codigo como no-ops, asi
 * que volver a encenderlo es descomentar esta linea y recompilar la ROM.
 */
#define DEBUG_FLP_DSTR
#define REG_ZZ_DEBUG   0x1FC
#define ZZ_DEBUG_MAGIC_INIT  0xDB600001
#ifdef DEBUG_FLP_DSTR
static void dstr(const char *msg)
{
   static char arm_message[160];
   static int  initialized = 0;
   char *p = arm_message;
   int n = 0;
   ULONG msg_len;

   if (!initialized) {
      *((volatile uint32_t *)(Z3660_REGS + REG_ZZ_DEBUG)) = ZZ_DEBUG_MAGIC_INIT;
      initialized = 1;
   }
   if (msg != NULL)
      while (*msg && n < (int)sizeof(arm_message) - 2) { *p++ = *msg++; n++; }
   *p++ = 0;

   /* The ARM reads that memory, so the bytes must leave the cache first. */
   msg_len = (ULONG)(p - arm_message);
   CachePreDMA((APTR)arm_message, &msg_len, 0);
   *((volatile uint32_t *)(Z3660_REGS + REG_ZZ_DEBUG)) = (ULONG)arm_message;
   CachePostDMA((APTR)arm_message, &msg_len, 0);
}
/* Minimal formatter: "label u=<dec> a=<hex>" without pulling in libc (a device
 * must not depend on it). */
static void dstr_kv(const char *label, long unit, unsigned long a, unsigned long b)
{
   char buf[96];
   char *p = buf;
   const char *s;

   for (s = label; *s && (p - buf) < 60; s++) *p++ = *s;
   *p++ = ' ';
   /* unit, decimal (small, non-negative) */
   { char t[12]; int n = 0; unsigned long v = (unsigned long)unit;
     if (v == 0) t[n++] = '0';
     while (v && n < 11) { t[n++] = '0' + (v % 10); v /= 10; }
     while (n) *p++ = t[--n]; }
   *p++ = ' ';
   /* a and b in hex, 8 digits each */
   for (int which = 0; which < 2; which++) {
      unsigned long v = which ? b : a;
      for (int i = 28; i >= 0; i -= 4) *p++ = "0123456789ABCDEF"[(v >> i) & 0xF];
      *p++ = ' ';
   }
   *p = 0;
   dstr(buf);
}
#else
static void dstr(const char *msg) { (void)msg; }
static void dstr_kv(const char *label, long unit, unsigned long a, unsigned long b)
{ (void)label; (void)unit; (void)a; (void)b; }
#endif

static void change_mount_process(void);

static void change_poll_task(void);
static void change_task_start(void);
static void change_task_stop(void);

/* State shared with the polling task; declared up here because init_device
 * reports the task pointer as proof the task came up. */
static struct Task *change_task = NULL;
static struct MsgPort *change_port = NULL;
static struct timerequest *change_treq = NULL;
static struct Task *change_stopper = NULL;
static volatile int change_task_quit = 0;

/*
 * Unidad cuya imagen acaba de aparecer, para el Process que arranca el handler.
 * La tarea del cambio no puede arrancarlo ella misma: DeviceProc necesita un
 * contexto de DOS y una tarea de exec no lo tiene (medido en hardware: base
 * valida, llamada hecha, y el handler no arranca). CreateNewProc si funciona
 * desde una tarea, asi que esta tarea pide un Process y el Process hace el
 * trabajo.
 */
static volatile ULONG change_mount_pending = 0;

/*
 * expansion.library para AddBootNode(). La que usa init_device es local y se
 * cierra al salir, asi que aqui hace falta una propia, abierta desde el
 * Process (que si tiene contexto de DOS).
 */
struct ExpansionBase *ExpansionBase = NULL;
static volatile int  change_mount_started = 0;

static struct Library __attribute__((used)) *init_device(uint8_t *seg_list asm("a0"), struct Library *dev asm("d0"))
{
    (void)seg_list;
    (void)dev;
    struct Library* ExpansionBase;
    SysBase = getSysbase();

    /*
     * NO se abre dos.library aqui.
     *
     * Este init corre cuando strap carga el driver, mucho antes de que exista
     * dos.library: la prueba esta en el log, "FLP: init ok" sale antes de
     * "[PISCSI] Copy file system 1". Un OpenLibrary aqui devuelve NULL, y el
     * DeviceProc de la tarea del cambio se quedaria sin base y no haria nada
     * -- exactamente lo que se midio en el primer intento.
     *
     * Se abre tarde, en change_get_dosbase(), cuando ya hay un cambio de disco
     * que atender: para entonces DOS lleva rato funcionando.
     */
    (void)0;

    dev_base = AllocMem(sizeof(struct pifloppy_base), MEMF_PUBLIC | MEMF_CLEAR);
    /*
     * No tocar el puntero si la reserva fallo.
     *
     * Esta linea escribia en dev_base SIN comprobarlo, y este init corre durante
     * el Kickstart: un AllocMem que devuelva NULL aqui no da un error, da una
     * escritura en la direccion 8, que en el Amiga es la tabla de vectores de
     * excepcion. O sea: la maquina se reinicia sola, en bucle, sin imprimir nada.
     * Si la reserva falla, lo correcto es no inicializarse y dejar que el resto
     * del arranque siga.
     */
    if (dev_base == NULL)
        return 0;
    dev_base->pi_dev = (struct Device *)dev;
    LONG ok = 0;
    struct ConfigDev* cd = NULL;

    /* Belt and braces. The loader now zeroes the BSS, but this driver is loaded
     * by hand (no crt0) and used to inherit whatever bytes followed the image,
     * so anything whose correctness depends on starting at zero is set here
     * explicitly rather than trusted to the loader. */
    change_task = NULL;
    change_port = NULL;
    change_treq = NULL;
    change_stopper = NULL;
    change_task_quit = 0;

    if ((ExpansionBase = (struct Library*)OpenLibrary((uint8_t*)"expansion.library", 0L))) {
        // Find Z3660
        if ((cd = (struct ConfigDev*)FindConfigDev(cd, 0x144B, 0x1))) {
            ok = 1;
            debug_z3660("Z3660_Floppy: Z3660 found.\n");
            Z3660_REGS = (ULONG)cd->cd_BoardAddr;

            /* *** TRAZA DE PRUEBA (quitar al cerrar el diagnostico) ***
             *
             * Segura AQUI y solo aqui: dstr escribe su magic en
             * Z3660_REGS + 0x1FC, asi que con Z3660_REGS todavia a cero iria a
             * la direccion 0x1FC del Amiga, que es memoria baja de exec. Puesta
             * despues de resolver la base, publica el puntero de la reserva y la
             * base de la placa: que salga prueba que el AllocMem, el OpenLibrary
             * y el FindConfigDev han ido bien. */
            dstr_kv("FLP: i1 devbase/regs=", 0, (unsigned long)dev_base, Z3660_REGS);

            for (int i = 0; i < NUM_FLOPPY_UNITS; i++) {
                /*
                 * Structures only. Deliberately NOT reading DRVTYPE / geometry
                 * here: those describe the state at boot, and with nothing
                 * mounted yet every unit would read as absent, a snapshot the
                 * driver would then keep forever (that is what made "Mount
                 * ADF0:" fail after the user mounted a disk from the menu).
                 * Everything that depends on the media is asked for live, in
                 * TD_CHANGESTATE / TD_GETGEOMETRY / get_blocksize().
                 */
                dev_base->units[i].change_int.lh_Head = (struct Node *)&dev_base->units[i].change_int.lh_Tail;
                dev_base->units[i].change_int.lh_Tail = NULL;
                dev_base->units[i].change_int.lh_TailPred = (struct Node *)&dev_base->units[i].change_int.lh_Head;
                dev_base->units[i].regs_ptr = Z3660_REGS + PIFLOPPY_OFFSET;
                dev_base->units[i].unit_num = i;
                dev_base->units[i].enabled = 1;
                dev_base->units[i].present = 1;
                dev_base->units[i].valid = 1;
                dev_base->units[i].disk_type = FLOPPY_TYPE_DD;
                dev_base->units[i].block_size = 512;
                dev_base->units[i].total_blocks = 0;
            }
        } else {
            debug_z3660("Z3660_Floppy: Z3660 not found!\n");
        }

        /* *** TRAZA DE PRUEBA (quitar al cerrar el diagnostico) ***
         *
         * Parte la ventana en dos. La de arriba (i1) sale y la del final (i2) no:
         * o sea que la muerte esta entre las dos, y las dos unicas cosas que hay
         * en medio son este bucle de las 8 unidades y el CloseLibrary que sigue.
         *   - si sale esta y no la i2  -> el culpable es el CloseLibrary
         *   - si no sale esta          -> el culpable es el bucle */
        dstr_kv("FLP: i1b loop done", 0, 0, 0);

        /* *** MEDIDO EN HARDWARE (060) ***
         *
         * Un `return 0` aqui, abortando el init justo despues de i1b, y el 060
         * ARRANCA. O sea que la muerte esta despues de i1b, dentro de esta funcion.
         *
         * Y el CloseLibrary ya se probo quitado: el sintoma no cambio. Asi que la
         * ventana queda reducida a DOS cosas, y es lo que separa este build:
         *
         *   (A) la llamada de traza del final, dstr_kv("FLP: i2 ...")
         *   (B) el valor de retorno, return dev (el dispositivo queda registrado)
         *       en vez de return 0
         *
         * Los dos builds que cascan - el original y el de la prueba del CloseLibrary -
         * tenian las dos. Aqui se quita (A) y se deja (B), que es el camino normal:
         *
         *   - SI ARRANCA -> el culpable es la traza final. Y como el build original
         *                   tambien la llevaba, la cascada que llevamos toda la
         *                   sesion persiguiendo puede ser la propia instrumentacion,
         *                   y el driver estar bien.
         *   - SI NO ARRANCA -> el culpable es el registro del dispositivo tras el
         *                   InitResident. */
    } else {
        debug_z3660("Z3660_Floppy: failed to open expansion.library!\n");
    }
    /* The polling task is NOT started here.
     *
     * It was, and this is the one `CreateTask()` call in the whole driver.
     * Measured on hardware: with PIFLP_LOAD=1 the 060 does not boot, and the ARM
     * console shows the driver being copied and relocated and then nothing - the
     * machine resets in a loop right after "[PIFLOPPY] ADF0 node: ...", i.e. at the
     * InitResident that follows the PiFLP_DRIVER write, which is exactly where
     * this function runs. With PIFLP_LOAD=0 the driver is never initialised and
     * the same ROM boots. A task needs exec fully up, and this init runs while
     * the Kickstart is still bringing the system together (the comment above says
     * as much for dos.library: "long before dos.library exists").
     *
     * This is why the call was moved to open() for a while, and that was wrong.
     * The theory behind it - that init_device itself took the machine down - was
     * measured while this function ended with a dstr_kv() trace, and that trace
     * ALONE resets the 060 (see 115c567: remove it and the machine boots). So the
     * measurement never isolated CreateTask: it measured the trace. With the
     * trace gone, init_device runs to the end and the driver initialises.
     *
     * And keeping the call in open() makes the mounting IMPOSSIBLE, which is what
     * the ARM console finally showed: tick an ADF in the menu, the firmware prints
     * "[ADF] slot N: ADF M mounted", and not one FLP: line follows. Nothing opens a
     * unit at boot (there is no boot node on purpose, see bootrom.asm), so nothing
     * ran the poll task, so nothing noticed the mount.
     *
     * The task is self-contained on purpose: it creates its own port and its own
     * timer request inside itself, so it does not need anything set up here. All
     * it needs is to exist.
     *
     * NO trace after this call: a dstr_kv at the end of init_device resets the
     * machine, and it would be read as "CreateTask did it" all over again. */
    change_task_start();

    return (ok > 0) ? dev : 0;
}

/* ============================================================
 * Polling task: notice media changes made behind AmigaOS's back
 * ============================================================
 *
 * The on-screen menu mounts and ejects ADFs from the ARM while the guest runs.
 * The driver can publish that through TD_CHANGENUM and the change interrupt, but
 * a device is passive: it only runs when the system sends it a command, and if
 * nobody has a unit open, no command ever arrives -- which is exactly the state
 * the unit is in right after the user mounts something. So the change is never
 * noticed and the filesystem keeps asking for a volume that is already there.
 *
 * Hence a task that runs from boot, not from the first open: the open case is
 * the one that already worked. It keeps change_num in step with the ARM, so
 * that a later TD_CHANGENUM (which is what the filesystem compares) reports the
 * truth instead of a stale count. If someone did register a TD_ADDCHANGEINT it
 * also fires it, but nothing depends on that: with no volume mounted there is
 * usually nobody listening, and updating the counter is what actually helps.
 *
 * This task closes that gap by polling the ARM's global change counter (a
 * register with no state: it needs no unit selected, so it cannot disturb a
 * transfer in progress). Only when it moves does the task select each unit and
 * look closer, and even then it holds Forbid() just around its own register
 * accesses.
 *
 * 500 ms is a compromise: fast enough that the volume appears on its own, slow
 * enough to be irrelevant to the CPU.
 */
#define CHANGE_POLL_MICROS  500000   /* 500 ms, in the form timer.device wants */

static ULONG change_read_global(void)
{
   return *((volatile uint32_t *)(Z3660_REGS + PIFLOPPY_OFFSET + PIFLP_CMD_CHANGE_GLOBAL));
}

/*
 * Cuerpo del Process que arranca el handler de DOS de una unidad ADF.
 *
 * Corre con contexto de DOS (por eso es un Process y no la tarea del cambio) y
 * hace lo mismo que hace "Mount ADFn:" a mano cuando funciona: sacar el nodo
 * de la lista de DOS, volver a meterlo y arrancar su proceso de filesystem.
 * Quitar y volver a poner es lo que hace que DOS vuelva a mirarlo: con el nodo
 * ya puesto, DOS lo da por intentado y ni "dir adfn:" ni "Mount adfn:" hacen
 * nada (medido).
 *
 * Recorre las unidades que tengan algo pendiente; si el proceso tarda mas que
 * una insercion, la siguiente se coge en la vuelta siguiente.
 */
static void change_mount_process(void)
{
    /*
     * SIN dos puntos, y es importante: FindDosEntry compara contra el nombre
     * que tiene el nodo en la lista de DOS, y ese nombre es "ADF0" a secas
     * (len 4 -- lo dice el volcado del firmware). Buscando "ADF0:" no
     * encontraba nada nunca, asi que el Rem/AddBootNode no llegaba a
     * ejecutarse: por eso la traza salia con el tercer numero a cero.
     */
    char nombre[] = "ADF0";

    for (;;)
    {
        /*
         * Mascara de bits, y no una sola unidad: una insercion mueve el
         * contador de varias unidades a la vez (en la traza salen 0, 1 y 2),
         * y con una unica variable la tarea la sobrescribia tres veces antes
         * de que este proceso la leyese. Solo se atendia la ultima -- la 2 --
         * y la 0, que es la que el usuario marca, se perdia.
         */
        ULONG pend = change_mount_pending;
        int u;

        if (!pend)
        {
            /* Nada pendiente: dormir hasta que la tarea avise. */
            Delay(10);   /* 0.2 s, sondeo barato */
            continue;
        }

        for (u = 0; u < NUM_FLOPPY_UNITS; u++)
        {
            struct DosList *dl;

            if (!(pend & (1UL << u)))
                continue;
            change_mount_pending &= ~(1UL << u);

            /*
             * Traza por pasos. El firmware solo conserva la ULTIMA escritura de
             * debug, asi que si el proceso se cuelga o peta a mitad, el numero
             * de paso que sobreviva dice exactamente hasta donde llego:
             *
             *   1 - el Process se ha despertado y va a atender esta unidad
             *   2 - MakeDosNode ha vuelto (2o valor: 1 si devolvio nodo)
             *   3 - AddBootNode hecho
             *   4 - DeviceProc ha vuelto
             */


            nombre[3] = (char)('0' + u);

            /*
             * Sacar el nodo y volver a darlo de alta con AddBootNode, que es
             * la secuencia que usa el propio boot ROM (y el Mount de C: cuando
             * funciona a mano).
             *
             * AddDosEntry solo lo ponia en la lista de dispositivos, y eso no
             * basta: el handler arranca y abre la unidad, pero DOS no llega a
             * montar el volumen -- medido, abre y no pide ni el estado del
             * disco. Montar es AddBootNode: encola el nodo en la MountList y
             * es la pasada de montaje de DOS la que arranca el handler y crea
             * el volumen. El boot ROM ya lo hacia, pero al arrancar, con la
             * unidad vacia: fallaba y dejaba el nodo por intentado. Aqui se
             * hace con la imagen ya dentro.
             *
             * RemDosEntry primero: AddBootNode encola, y encolar un nodo que
             * ya esta en una lista la corrompe.
             */
            if (!ExpansionBase)
                ExpansionBase = (struct ExpansionBase *)
                    OpenLibrary((uint8_t *)"expansion.library", 0);

            /*
             * La lista HAY QUE BLOQUEARLA antes, y pasarle a FindDosEntry la
             * cabeza que devuelve LockDosList. Con NULL no busca en todas:
             * FindDosEntry empieza con "if (!dlist) return NULL;" y sale sin
             * mirar nada. Por eso la traza salia siempre con el tercer numero
             * a cero.
             *
             * Los dos puntos del nombre dan igual: FindDosEntry los quita el
             * solo ("if (size && end[-2] == ':') size--").
             */
            ULONG candado = LDF_DEVICES | LDF_READ;
            struct DosList *cabeza = LockDosList(candado);

            dl = FindDosEntry(cabeza, (uint8_t *)nombre, LDF_DEVICES);
            if (dl)
                RemDosEntry(dl);
            UnLockDosList(candado);

            /*
             * ★ Replicar C:Mount, ahora que tenemos su fuente de verdad
             *   (v40_src/workbench/c/mount/mount.c, funcion CreateDosEntry).
             *
             * Lo que hace Mount, y donde yo me equivocaba en los intentos
             * anteriores, en los tres sitios:
             *
             *   node = MakeDosEntry(nombre, DLT_DEVICE)     <- dos.library,
             *                                                  NO MakeDosNode
             *   node->dol_misc.dol_handler.dol_Startup = fssm
             *   node->dol_misc.dol_handler.dol_Handler = "L:FastFileSystem"
             *   ... parchear desde FileSystem.resource si hay DosType igual ...
             *   AddDosEntry(node)                            <- NO AddBootNode
             *   y al final, si ACTIVATE: DeviceProc("ADFn:")
             *
             * Yo usaba MakeDosNode, dejaba dol_Handler a cero, y llamaba a
             * AddBootNode. Por eso el nodo se creaba y el handler no arrancaba:
             * DeviceProc no tenia ni seglist ni nombre de fichero que cargar.
             *
             * El vector de entorno es el DosEnvec, en el orden de mount.c
             * (ENV_VECTORSIZE..ENV_DOSTYPE), con de_TableSize 18. Los valores
             * son los de la entrada de DEVS:MountList que monta en esta maquina.
             */
            if (DOSBase)
            {
                static struct FileSysStartupMsg fssm;
                static char   nom_dos[8];
                static UBYTE  nom_dev[32];
                static UBYTE  nom_fs[32];
                static ULONG  vector[19];
                struct DosList *nodo;
                LONG            add;
                char nombre_dos[] = "ADF0:";

                nombre_dos[3] = (char)('0' + u);

                /*
                 * MakeDosEntry quiere una CADENA C terminada en cero, no un
                 * BSTR. En mount.c es "char fixedName[30]" y le mete un 0 al
                 * final. Pasandole un BSTR el nombre llega como "\x04ADF0",
                 * AddDosEntry lo rechaza, y DeviceProc no llega a llamarse
                 * -- que es justo lo que salia en la traza (paso 3 = 0).
                 * En mayusculas y sin dos puntos, como hace ToUpper() alli.
                 */
                nom_dos[0] = 'A'; nom_dos[1] = 'D'; nom_dos[2] = 'F';
                nom_dos[3] = (char)('0' + u);
                nom_dos[4] = 0;

                if (!nom_dev[0])
                {
                    /*
                     * ★ Las longitudes las cuenta el COMPILADOR, con sizeof.
                     *
                     * Estaban puestas a mano (22 y 17) y eran falsas: son 19 y
                     * 16. Un BSTR con la longitud de mas hace que DeviceProc y
                     * LoadSeg lean un byte de basura detras de la cadena, y el
                     * proceso peta con Address Error -- que es exactamente el
                     * Guru #80000003 que salia, en la tarea "Z3660 ADF Mount".
                     *
                     * Con sizeof no hay nada que contar a ojo.
                     */
                    static const char dv[]  = "z3660_floppy.device";
                    static const char fsn[] = "L:FastFileSystem";
                    int kd = (int)(sizeof(dv)  - 1);
                    int kf = (int)(sizeof(fsn) - 1);

                    nom_dev[0] = (UBYTE)kd;
                    for (int k = 0; k < kd; k++) nom_dev[1 + k] = (UBYTE)dv[k];
                    nom_fs[0]  = (UBYTE)kf;
                    for (int k = 0; k < kf; k++) nom_fs[1 + k] = (UBYTE)fsn[k];
                }

                /* El vector de entorno, en el orden de mount.c */
                vector[0]  = 18;            /* de_TableSize */
                vector[1]  = 128;          /* de_SizeBlock, en longwords (512>>2) */
                vector[2]  = 0;            /* de_SecOrg */
                vector[3]  = 2;            /* de_Surfaces */
                vector[4]  = 1;            /* de_SectorsPerBlock */
                vector[5]  = 11;           /* de_BlocksPerTrack */
                /*
                 * de_Reserved = 2, no 1.
                 *
                 * Es el numero de bloques reservados al principio de la
                 * particion: 0 = bloque de arranque, 1 = bloque raiz. El
                 * filesystem calcula donde esta la raiz a partir de este valor,
                 * asi que con 1 la busca en el sitio equivocado, lee basura y
                 * el volumen sale como SIN FORMATO -- que es justo lo que se
                 * veia. Dos es lo estandar en disquete, y es tambien lo que
                 * ponia el firmware antes de que yo copiase el 1 de la entrada
                 * hecha a mano del MountList.
                 */
                vector[6]  = 1;            /* de_Reserved: 1, como su entrada que monta */
                vector[7]  = 0;            /* de_PreAlloc */
                vector[8]  = 0;            /* de_Interleave */
                vector[9]  = 0;            /* de_LowCyl */
                vector[10] = 79;           /* de_HighCyl */
                vector[11] = 5;            /* de_NumBuffers */
                vector[12] = 0;            /* de_BufMemType: 0, como su entrada */
                vector[13] = 0x7FFFFFFF;   /* de_MaxTransfer */
                vector[14] = 0xFFFFFFFE;   /* de_Mask (bit 0 a 0) */
                vector[15] = 0;            /* de_BootPri */
                vector[16] = 0x444F5301;   /* de_DosType: DOS\1, como su MountList */
                vector[17] = 1200;         /* BAUD, sin uso en discos */
                vector[18] = 0;            /* CONTROL */

                fssm.fssm_Unit    = (ULONG)u;
                fssm.fssm_Device  = (ULONG)MKBADDR(nom_dev);
                fssm.fssm_Environ = (ULONG)MKBADDR(vector);
                fssm.fssm_Flags   = 1;     /* Flags = 1, como su MountList */

                nodo = MakeDosEntry(nom_dos, DLT_DEVICE);
                if (nodo)
                    nodo->dol_Type = DLT_DEVICE;   /* mount.c lo pone a mano */

                if (nodo)
                {
                    nodo->dol_misc.dol_handler.dol_Startup   = (ULONG)MKBADDR(&fssm);
                    /*
                     * ★ dol_Handler es un BPTR, no un BSTR.
                     *
                     * La cabecera (filehandler.h / dosextens.h) lo declara
                     * BSTR, pero el propio codigo de Commodore lo trata como
                     * BPTR en todas partes:
                     *
                     *   cli_init.c:464   node->...dol_Handler = TOBPTR(handler);
                     *   blib.c:902       loadsegbstr(node->...dol_Handler);
                     *   device.c:324     strcmp(BADDR(fs->fssm_Device), ...);
                     *
                     * Pasandole el puntero sin desplazar, DOS hace BADDR() sobre
                     * el -- lo multiplica por 4 -- y salta a una direccion que
                     * no existe: Address Error, Guru #80000003 en la tarea
                     * "Z3660 ADF Mount". Ese era el cuelgue.
                     */
                    nodo->dol_misc.dol_handler.dol_Handler   = (BSTR)MKBADDR(nom_fs);
                    nodo->dol_misc.dol_handler.dol_SegList   = 0;
                    nodo->dol_misc.dol_handler.dol_GlobVec   = 0xFFFFFFFF;  /* GlobVec = -1, como su MountList */
                    nodo->dol_misc.dol_handler.dol_StackSize = 600;
                    nodo->dol_misc.dol_handler.dol_Priority  = 10;

                    add = AddDosEntry(nodo);

                    /*
                     * OJO con ese valor: en AmigaDOS DOSTRUE es -1 y DOSFALSE
                     * es 0, al contrario que el TRUE=1 de exec. El -1 que
                     * salia en la traza era EXITO, no fallo -- el nodo si se
                     * estaba anadiendo. Se compara contra 0 explicito, que es
                     * lo que significa DOSFALSE, para que no haya duda.
                     */
                    if (add != 0)
                        DeviceProc((uint8_t *)nombre_dos);
                    else
                        FreeDosEntry(nodo);
                }
            }


            /* Y arrancar su handler, que es lo que monta el volumen. */
            /* Y el arranque del handler lo hace la pasada de montaje de DOS
             * al encontrar el nodo en la MountList. Se anota el resultado por
             * si hay que volver a mirarlo. */
        }
    }
}

static void change_poll_task(void)
{
   ULONG last_global;
   int have_timer = 0;
   int first_round = 1;

   /*
    * The port and the timer request are created HERE, inside the task, and not
    * from init_device where the rest of the setup happens. A MsgPort remembers
    * the task that created it (mp_SigTask) and CreatePort takes the signal bit
    * from that same task, so a port made from init_device has its replies
    * signalled to the boot-time task -- and this task would sit in Wait() for a
    * bit that is never set for it. Made here, both belong to this task and the
    * reply wakes it up.
    */
   change_port = CreatePort(NULL, 0);
   if (change_port != NULL)
      change_treq = (struct timerequest *)CreateExtIO(change_port, sizeof(struct timerequest));

   if (change_treq != NULL) {
      if (OpenDevice((CONST_STRPTR)TIMERNAME, UNIT_MICROHZ, (struct IORequest *)change_treq, 0) == 0)
         have_timer = 1;
      else {
         DeleteExtIO((struct IORequest *)change_treq);   /* nothing to close */
         change_treq = NULL;
      }
   }

   if (!have_timer) {
      /* Without a timer there is no interval to wait for, and Wait() would just
       * block forever. Say so and go, rather than sitting there doing nothing. */
      dstr_kv("FLP: poll NO TIMER port=", 0, (unsigned long)change_port, 0);
      goto done;
   }

   last_global = change_read_global();

   while (!change_task_quit) {
      struct timeval tv;

      /*
       * The interval has to come from timer.device. Wait() takes no timeout:
       * given only signal bits it blocks until one arrives and would never wake
       * up on its own. Delay() would keep the interval but busy-waits the whole
       * time, and a task that busy-waits 500 ms out of every 500 ms steals the
       * CPU from everything else for no reason.
       */
      tv.tv_secs = 0;
      tv.tv_micro = CHANGE_POLL_MICROS;
      change_treq->tr_node.io_Command = TR_ADDREQUEST;
      change_treq->tr_time = tv;
      SendIO((struct IORequest *)change_treq);

      ULONG sigs = Wait((1UL << change_port->mp_SigBit) | SIGBREAKF_CTRL_C);

      if (sigs & SIGBREAKF_CTRL_C) {
         /* Told to quit, and the timer may still be pending: abort it and reap
          * it before the port goes away, or the reply lands on freed memory. */
         if (!CheckIO((struct IORequest *)change_treq)) {
            AbortIO((struct IORequest *)change_treq);
            WaitIO((struct IORequest *)change_treq);
         }
         break;
      }

      WaitIO((struct IORequest *)change_treq);   /* reap the expired request */

      ULONG now = change_read_global();
      if (first_round) {
         /* Once, before anything is mounted: proves the task is alive and the
          * timer is actually waking it, which is the difference between "the
          * counter never moved" and "there is no task polling at all". */
         first_round = 0;
         dstr_kv("FLP: poll alive, counter=", 0, (unsigned long)now, 0);
      }
      if (now != last_global) {
         last_global = now;
         /*
          * Cuantos avisos de cambio tiene registrados cada unidad AHORA MISMO.
          *
          * Es la ultima pregunta que queda: el Cause() de mas abajo recorre
          * estas listas, y si estan vacias no despierta a nadie. El sintoma
          * medido es exactamente ese -- se mete la imagen desde el menu, el
          * driver ve el cambio ("poll saw change"), y no pasa nada mas: ni un
          * CHANGESTATE, ni un read, ni volumen.
          *
          * El handler del filesystem solo llama a TD_ADDCHANGEINT cuando tiene
          * algo que vigilar, y al arrancar las unidades estan vacias, asi que
          * lo esperable es 0. Se cuenta aqui y se mete en el mismo mensaje,
          * porque el firmware solo conserva la ultima escritura de debug.
          */
         {
            /*
             * Los dos contadores de la unidad 0 y cuantos avisos hay
             * registrados. Es lo que decide si el Cause() de mas abajo llega
             * a ejecutarse:
             *
             *   changed = (arm_change != u->change_num)
             *
             * arm_change lo lee el driver del registro PIFLP_CMD_CHANGE de la
             * ARM, pero u->change_num lo incrementa TAMBIEN el propio driver en
             * los caminos de insert/eject del menu. Dos escritores sobre el
             * mismo contador: basta con que se desincronicen una vez para que
             * changed sea falso para siempre y no se cause nunca mas el aviso.
             * Si arm == stored aqui, ese es el bug.
             */
            int nreg = 0;
            ULONG a0, s0;
            for (int i = 0; i < NUM_FLOPPY_UNITS; i++) {
               struct Node *n;
               for (n = dev_base->units[i].change_int.lh_Head; n->ln_Succ != NULL; n = n->ln_Succ)
                  nreg++;
            }
            Forbid();
            *((volatile uint32_t *)(Z3660_REGS + PIFLOPPY_OFFSET + PIFLP_CMD_DRVNUM)) = 0;
            a0 = *((volatile uint32_t *)(Z3660_REGS + PIFLOPPY_OFFSET + PIFLP_CMD_CHANGE));
            Permit();
            s0 = dev_base->units[0].change_num;
            dstr_kv("FLP: chg u0 arm/stored/regs=", (long)a0, (unsigned long)s0, (unsigned long)nreg);
         }

         for (int i = 0; i < NUM_FLOPPY_UNITS; i++) {
            struct pifloppy_unit *u = &dev_base->units[i];
            ULONG arm_change;
            int changed;

            /* Same register dance begin_io does, so it must not overlap one:
             * Forbid() keeps the filesystem from starting an IORequest while we
             * have a unit selected. Held over a couple of register reads, never
             * across anything that waits. */
            Forbid();
            *((volatile uint32_t *)(Z3660_REGS + PIFLOPPY_OFFSET + PIFLP_CMD_DRVNUM)) = i;
            arm_change = *((volatile uint32_t *)(Z3660_REGS + PIFLOPPY_OFFSET + PIFLP_CMD_CHANGE));
            changed = (arm_change != u->change_num);
            if (changed) {
               u->change_num = arm_change;
               u->change_pending = 1;   /* the next CMD_UPDATE reports it */
            }
            Permit();

            if (changed)
               pifloppy_cause_change_int(u);

            /*
             * ★ Y ademas, arrancar el handler de DOS para esa unidad, ahora.
             *
             * Es el eslabon que faltaba en todo el trabajo de los ADF, y el que
             * explica el sintoma completo: se mete una imagen, esta tarea lo ve
             * (el contador de la ARM se mueve), avisa con Cause()... y no hay
             * nadie escuchando. La traza lo confirma: regs=0. Un handler solo se
             * registra para el aviso de cambio cuando ya tiene un volumen que
             * vigilar, y con la unidad vacia al arrancar no hay ninguno.
             *
             * Y arrancarlo al arrancar el sistema empeora las cosas: abre la
             * unidad vacia, no encuentra disco, no se registra nunca, y el nodo
             * queda como "ya intentado", de modo que ni "dir adf0:" ni
             * "Mount ADF0:" vuelven a mirarlo. Medido en hardware.
             *
             * Lo que si funciona, tambien medido, es "Mount ADF0:" a mano con
             * la imagen ya metida: DOS arranca el handler en ese instante,
             * encuentra el disco y monta el volumen. DeviceProc() es esa misma
             * llamada -- la de dentro de Mount para arrancar el proceso del
             * filesystem -- y se puede hacer desde un Task de exec.
             *
             * Si no hay dos.library o el nombre no existe, no pasa nada: no hay
             * riesgo de romper nada.
             */
            if (changed)
               {
                  /*
                   * dos.library se abre AQUI, la primera vez que hay un cambio
                   * que atender: es el primer momento en que se puede (ver la
                   * nota de init_device) y tambien el primero en que hace falta.
                   */
                  if (!DOSBase)
                     DOSBase = (struct DosLibrary *)OpenLibrary((uint8_t *)"dos.library", 0);

                  /* Una sola escritura sobrevive por sondeo, asi que el numero
                   * de unidad y si hay base van en el mismo mensaje. */
                  dstr_kv("FLP: chg devproc unit/base=", (long)u->unit_num,
                          (unsigned long)DOSBase, 0);

                  if (DOSBase)
                  {
                     /*
                      * ★ Pero solo si ESA unidad tiene disco dentro.
                      *
                      * El firmware mueve el contador de cambio de varias
                      * unidades a la vez -- en la traza se ven las 0, 1 y 2 --
                      * asi que "changed" no significa "a esta le han metido una
                      * imagen". Encolar una unidad vacia la monta de mas: el
                      * usuario marco la 0 y aparecieron montadas la 0 y la 1.
                      *
                      * PIFLP_CMD_DISKINSERTED es el registro que el propio
                      * CMD_UPDATE ya consulta para saber si hay disco, asi que
                      * se pregunta lo mismo aqui. Mismo cuidado con Forbid()
                      * que begin_io: hay que elegir unidad antes de leer.
                      */
                     ULONG hay_disco;
                     Forbid();
                     *((volatile uint32_t *)(Z3660_REGS + PIFLOPPY_OFFSET + PIFLP_CMD_DRVNUM)) = u->unit_num;
                     hay_disco = *((volatile uint32_t *)(Z3660_REGS + PIFLOPPY_OFFSET + PIFLP_CMD_DISKINSERTED));
                     Permit();

                     if (hay_disco)
                        change_mount_pending |= (1UL << u->unit_num);
                     else
                        dstr_kv("FLP: chg sin disco, se ignora unit=", (long)u->unit_num,
                                (unsigned long)hay_disco, 0);

                     if (!change_mount_started)
                     {
                        struct TagItem tags[4];
                        change_mount_started = 1;
                        tags[0].ti_Tag  = NP_Entry;
                        tags[0].ti_Data = (ULONG)(uintptr_t)&change_mount_process;
                        tags[1].ti_Tag  = NP_Name;
                        tags[1].ti_Data = (ULONG)(uintptr_t)"Z3660 ADF mount";
                        tags[2].ti_Tag  = NP_StackSize;
                        tags[2].ti_Data = 8000;
                        tags[3].ti_Tag  = TAG_DONE;
                        tags[3].ti_Data = 0;
                        CreateNewProc(tags);
                     }
                  }
               }
         }
      }
   }

done:
   /* The task owns the request and the port, so it tears them down itself. */
   if (change_treq != NULL) {
      CloseDevice((struct IORequest *)change_treq);
      DeleteExtIO((struct IORequest *)change_treq);
      change_treq = NULL;
   }
   if (change_port != NULL) {
      DeletePort(change_port);
      change_port = NULL;
   }

   change_task = NULL;
   if (change_stopper != NULL)          /* tell the stopper we are gone */
      Signal(change_stopper, SIGBREAKF_CTRL_F);
   RemTask(NULL);   /* never returns */
}

/* Started once, from init_device. It deliberately does NOT wait for an open:
 * the whole point is to notice a mount made while no unit is open. */
static void change_task_start(void)
{
   if (change_task != NULL)
      return;

   change_task_quit = 0;
   change_task = CreateTask((CONST_STRPTR)"Z3660 floppy poll", 0, change_poll_task, 4096);
}

/* Called only from expunge. The task is signalled, then we wait for its own
 * signal rather than polling with Delay(): Delay() busy-waits without giving up
 * the CPU, so from a higher-priority context it would starve the very task it
 * is waiting for. */
static void change_task_stop(void)
{
   if (change_task == NULL)
      return;

   change_task_quit = 1;
   change_stopper = FindTask(NULL);
   Signal(change_task, SIGBREAKF_CTRL_C);
   while ((SetSignal(0, 0) & SIGBREAKF_CTRL_F) == 0)
      Wait(SIGBREAKF_CTRL_F);
   change_stopper = NULL;
   /* No teardown here: the task closed the device and deleted the port on its
    * way out, and it signals us only after doing so. */
}

static uint8_t* __attribute__((used)) expunge(struct Library *dev asm("a6"))
{
   (void)dev;
   change_task_stop();
   return 0;
}

static void __attribute__((used)) open(struct Library *dev asm("a6"), struct IOExtTD *iotd asm("a1"), uint32_t num asm("d0"), uint32_t flags asm("d1"))
{
    (void)flags;
    (void)dev;
    int io_err = TDERR_BadUnitNum;
    int unit_num = num;

    /* *** TRAZA DE PRUEBA (quitar al cerrar el diagnostico) ***
     *
     * Lo primero de todo, antes de tocar nada. El log mostraba
     * "[ARM Debug #3] FLP: open OK unit 0" y despues un Software Failure con
     * nombre de tarea ADF1 y alerta #8000003D = "FPCP unimplemented integer
     * instruction" = trampa de linea F = el clasico "he saltado a basura".
     *
     * Esta traza parte el caso en dos, y es la unica pregunta que hace falta
     * responder ahora:
     *
     *   - SI aparece "open ENTER unit 1" -> el handler de ADF1 SI llego a
     *     nuestra puerta, o sea que el SegList y el filesystem son validos y el
     *     handler murio DESPUES, leyendo. El problema esta en el camino de
     *     lectura.
     *
     *   - SI NO aparece                -> el handler de ADF1 murio ANTES de abrir
     *     la unidad, o sea DENTRO del codigo del filesystem. Y entonces el
     *     sospechoso es el SegList que le escribe el firmware (SETFSH, el que
     *     dice "handler set from file system 1"): si apunta mal, el handler
     *     salta a basura y sale justo esa alerta.
     *
     * Segundo valor = el iotd, tercero = dev_base (que la unidad exista). */
    dstr_kv("FLP: open ENTER unit", (long)num, (unsigned long)iotd,
            (unsigned long)dev_base);

    if (iotd && unit_num < NUM_FLOPPY_UNITS) {
        /*
         * Any unit number in range may be opened. Do NOT gate this on a flag
         * read at init: with nothing mounted at boot every unit read as absent,
         * and the driver kept that snapshot forever, so Mount failed even after
         * the user put a disk in from the menu. Whether there is a disk is
         * answered live by TD_CHANGESTATE / TD_GETGEOMETRY, which is where it
         * belongs; opening a drive with no media is not an error, trackdisk
         * behaves the same way (DF0: can be opened with no disk in it).
         */
        io_err = 0;

        /* First point where the system can take a task. init_device runs during
         * the Kickstart, where CreateTask() takes the machine down (measured: the
         * 060 resets in a loop as soon as the driver is initialised); by the time
         * a unit is opened, DOS and exec are up. change_task_start() returns
         * immediately if the task already exists, so this is once only. */
        change_task_start();

        dstr_kv("FLP: open OK unit", (long)unit_num, 0, 0);
        iotd->iotd_Req.io_Unit = (struct Unit*)&dev_base->units[unit_num].unit;
        iotd->iotd_Req.io_Unit->unit_flags = UNITF_ACTIVE;
        iotd->iotd_Req.io_Unit->unit_OpenCnt = 1;
        debug("Z3660_Floppy: open unit %d OK\n", unit_num);
    }

    iotd->iotd_Req.io_Error = io_err;
    ((struct Library *)dev_base->pi_dev)->lib_OpenCnt++;
}

static uint8_t* __attribute__((used)) close(struct Library *dev asm("a6"), struct IOExtTD *iotd asm("a1"))
{
    (void)dev;
    (void)iotd;
    ((struct Library *)dev_base->pi_dev)->lib_OpenCnt--;
    return 0;
}

static void __attribute__((used)) begin_io(struct Library *dev asm("a6"), struct IORequest *io asm("a1"))
{
    (void)dev;
    if (dev_base == NULL || io == NULL)
        return;

    struct pifloppy_unit *u;
    u = (struct pifloppy_unit *)io->io_Unit;

    if (u == NULL) {
        debug("Z3660_Floppy: begin_io u=NULL cmd=%ld\n", io->io_Command);
        return;
    }

    debug("Z3660_Floppy: begin_io unit=%ld cmd=%ld\n", (ULONG)u->unit_num, (ULONG)io->io_Command);

    /* The change-polling task starts here as well as in open().
     *
     * open() alone misses the case this task exists for: an ADF mounted from the
     * on-screen menu with no unit ever opened from the Amiga. begin_io is the path
     * that always runs - trackdisk's own startup does I/O on the units - and by
     * then DOS and exec are up. Calling it from both places is free:
     * change_task_start() returns immediately if the task is already there. */
    change_task_start();

    io->io_Error = pifloppy_perform_io(u, io);

    // TD_ADDCHANGEINT returns a special value to indicate "don't reply"
    // The IORequest is kept by the driver and will be replied on disk change
    if (io->io_Error != IOERR_NOCMD) {
        if (!(io->io_Flags & IOF_QUICK)) {
            ReplyMsg(&io->io_Message);
        }
    }
}

static uint32_t __attribute__((used)) abort_io(struct Library *dev asm("a6"), struct IORequest *io asm("a1"))
{
    (void)dev;
    if (!io) return IOERR_NOCMD;
    io->io_Error = IOERR_ABORTED;
    return IOERR_ABORTED;
}

/*
 * The drive geometry is read on every use, not cached at init: the user mounts
 * an ADF from the on-screen menu long after the Amiga has booted, and the cached
 * values would still describe an empty drive. Same reasoning as get_blocksize().
 */
static uint32_t get_cylinders(uint8_t unit_num)
{
    uint32_t v = 0;
    WRITELONG(PIFLP_CMD_DRVNUMX, unit_num);
    READLONG(PIFLP_CMD_CYLINDERS, v);
    return v;
}

static uint32_t get_heads(uint8_t unit_num)
{
    uint32_t v = 0;
    WRITELONG(PIFLP_CMD_DRVNUMX, unit_num);
    READLONG(PIFLP_CMD_HEADS, v);
    return v;
}

static uint32_t get_secpertrack(uint8_t unit_num)
{
    uint32_t v = 0;
    WRITELONG(PIFLP_CMD_DRVNUMX, unit_num);
    READLONG(PIFLP_CMD_SECPERTRACK, v);
    return v;
}

uint32_t get_blocksize(uint8_t unit_num)
{
    uint32_t block_size;
    switch (unit_num) {
        case 0: READLONG(PIFLP_CMD_BLOCKSIZE0, block_size); break;
        case 1: READLONG(PIFLP_CMD_BLOCKSIZE1, block_size); break;
        case 2: READLONG(PIFLP_CMD_BLOCKSIZE2, block_size); break;
        case 3: READLONG(PIFLP_CMD_BLOCKSIZE3, block_size); break;
        case 4: READLONG(PIFLP_CMD_BLOCKSIZE4, block_size); break;
        case 5: READLONG(PIFLP_CMD_BLOCKSIZE5, block_size); break;
        case 6: READLONG(PIFLP_CMD_BLOCKSIZE6, block_size); break;
        case 7: READLONG(PIFLP_CMD_BLOCKSIZE7, block_size); break;
        default: block_size = 512; break;
    }
    return block_size;
}

uint32_t get_blocks(uint8_t unit_num)
{
    uint32_t blocks;
    switch (unit_num) {
        case 0: READLONG(PIFLP_CMD_BLOCKS0, blocks); break;
        case 1: READLONG(PIFLP_CMD_BLOCKS1, blocks); break;
        case 2: READLONG(PIFLP_CMD_BLOCKS2, blocks); break;
        case 3: READLONG(PIFLP_CMD_BLOCKS3, blocks); break;
        case 4: READLONG(PIFLP_CMD_BLOCKS4, blocks); break;
        case 5: READLONG(PIFLP_CMD_BLOCKS5, blocks); break;
        case 6: READLONG(PIFLP_CMD_BLOCKS6, blocks); break;
        case 7: READLONG(PIFLP_CMD_BLOCKS7, blocks); break;
        default: blocks = 0; break;
    }
    return blocks;
}

/*
 * Read/write sectors from/to ADF image via Z3660 FPGA
 * This is the core function that transfers data between Amiga memory
 * and the ADF image file on the ARM side
 */
uint8_t pifloppy_rw(struct pifloppy_unit *u, struct IORequest *io)
{
    struct IOStdReq *iostd = (struct IOStdReq *)io;
    struct IOExtTD *iotd = (struct IOExtTD *)io;

    uint8_t *data;
    uint32_t len;
    uint8_t unit_num;
    ULONG io_Offset;
    ULONG io_Actual;
    uint8_t sderr = 0;
    uint32_t block_size = 512;

    unit_num = u->unit_num;
    WRITELONG(PIFLP_CMD_DRVNUMX, u->unit_num);
    block_size = get_blocksize(u->unit_num);

    data = iotd->iotd_Req.io_Data;
    if (data == 0) {
        return IOERR_BADADDRESS;
    }
    len = iotd->iotd_Req.io_Length;
    if (len < block_size) {
        iostd->io_Actual = 0;
        return IOERR_BADLENGTH;
    }
    io_Offset = iostd->io_Offset;
    io_Actual = iostd->io_Actual;

    /*
     * Una unidad vacia no puede contestar a una lectura.
     *
     * El firmware, con el drive vacio, sale de la orden sin escribir un solo byte
     * en el buffer del que llama, y como aqui no se marcaba error, la lectura se
     * daba por buena: el manejador de ficheros se comia lo que hubiera en el
     * buffer como si fuera el bloque raiz del disco y se caia. Eso es lo que
     * pasaba en el arranque en cuanto el nodo empezo a resolverse (tres resets:
     * el handler se cae, el Amiga reinicia y reintenta).
     *
     * Una disquetera de verdad contesta TDERR_DiskChanged y el handler se queda
     * esperando al medio; el aviso de cambio lo despierta despues, y esa parte ya
     * funciona.
     */
    if (io->io_Command == CMD_READ || io->io_Command == TD_READ64 ||
        io->io_Command == NSCMD_TD_READ64) {
        uint32_t inserted;
        WRITELONG(PIFLP_CMD_DRVNUM, u->unit_num);
        READLONG(PIFLP_CMD_DISKINSERTED, inserted);
        if (!inserted) {
            iostd->io_Actual = 0;
            dstr_kv("FLP: read on empty drive", (long)u->unit_num, 0, 0);
            return TDERR_DiskChanged;
        }
    }

    switch (io->io_Command) {
        case TD_WRITE64:
        case NSCMD_TD_WRITE64:
        case TD_FORMAT64:
        case NSCMD_TD_FORMAT64:
            WRITELONG(PIFLP_CMD_WRITE_ADDR1, io_Offset);
            WRITELONG(PIFLP_CMD_WRITE_ADDR2, len);
            WRITELONG(PIFLP_CMD_WRITE_ADDR3, (uint32_t)data);
            if ((ULONG)data < 0x08000000)
                memcpy((uint8_t *)(Z3660_REGS + Z3660_DMA_BUFFER), data, len);
            WRITELONG(PIFLP_CMD_WRITE_ADDR4, io_Actual);
            WRITE_CMD(PIFLP_CMD_WRITE64, unit_num, data, len);
            break;

        case TD_READ64:
        case NSCMD_TD_READ64:
            WRITELONG(PIFLP_CMD_READ_ADDR1, io_Offset);
            WRITELONG(PIFLP_CMD_READ_ADDR2, len);
            WRITELONG(PIFLP_CMD_READ_ADDR3, (uint32_t)data);
            WRITELONG(PIFLP_CMD_READ_ADDR4, io_Actual);
            WRITE_CMD(PIFLP_CMD_READ64, unit_num, data, len);
            {
                ULONG dma;
                READLONG(PIFLP_CMD_USED_DMA, dma);
                if (dma != 0)
                    memcpy((uint8_t *)data, (uint8_t *)(Z3660_REGS + Z3660_DMA_BUFFER), len);
            }
            break;

        case TD_FORMAT:
        case CMD_WRITE:
            WRITELONG(PIFLP_CMD_WRITE_ADDR1, io_Offset);
            WRITELONG(PIFLP_CMD_WRITE_ADDR2, len);
            WRITELONG(PIFLP_CMD_WRITE_ADDR3, (uint32_t)data);
            if ((ULONG)data < 0x08000000)
                memcpy((uint8_t *)(Z3660_REGS + Z3660_DMA_BUFFER), data, len);
            WRITE_CMD(PIFLP_CMD_WRITE, unit_num, data, len);
            break;

        case CMD_READ:
            WRITELONG(PIFLP_CMD_READ_ADDR1, io_Offset);
            WRITELONG(PIFLP_CMD_READ_ADDR2, len);
            WRITELONG(PIFLP_CMD_READ_ADDR3, (uint32_t)data);
            WRITE_CMD(PIFLP_CMD_READ, unit_num, data, len);
            {
                ULONG dma;
                READLONG(PIFLP_CMD_USED_DMA, dma);
                if (dma != 0)
                    memcpy((uint8_t *)data, (uint8_t *)(Z3660_REGS + Z3660_DMA_BUFFER), len);
            }
            break;
    }

    if (sderr) {
        iostd->io_Actual = 0;
        if (sderr & FLOPPY_ERR_TIMEOUT)
            return TDERR_DiskChanged;
        if (sderr & FLOPPY_ERR_PARAM)
            return TDERR_SeekError;
        if (sderr & FLOPPY_ERR_ADDRESS)
            return TDERR_SeekError;
        if (sderr & FLOPPY_ERR_CRC)
            return TDERR_BadSecSum;
        if (sderr & FLOPPY_ERR_ILLEGAL)
            return TDERR_TooFewSecs;
        return TDERR_SeekError;
    } else {
        iostd->io_Actual = iotd->iotd_Req.io_Length;
    }

    return 0;
}

#define PIFLOPPY_ID_STRING "Z3660    Floppy  DF0   1.1 1111111111111111"

uint16_t ns_support[] = {
    NSCMD_DEVICEQUERY,
    CMD_RESET,
    CMD_READ,
    CMD_WRITE,
    CMD_UPDATE,
    CMD_CLEAR,
    CMD_START,
    CMD_STOP,
    CMD_FLUSH,
    TD_MOTOR,
    TD_SEEK,
    TD_FORMAT,
    TD_REMOVE,
    TD_CHANGENUM,
    TD_CHANGESTATE,
    TD_PROTSTATUS,
    TD_GETDRIVETYPE,
    TD_ADDCHANGEINT,
    TD_REMCHANGEINT,
    TD_GETGEOMETRY,
    TD_EJECT,
    NSCMD_TD_READ64,
    NSCMD_TD_WRITE64,
    NSCMD_TD_SEEK64,
    NSCMD_TD_FORMAT64,
    TAG_END,
};

#define DUMMYCMD iostd->io_Actual = 0; break;

uint8_t pifloppy_perform_io(struct pifloppy_unit *u, struct IORequest *io)
{
    struct IOStdReq *iostd = (struct IOStdReq *)io;
    struct IOExtTD *iotd = (struct IOExtTD *)io;
    uint8_t err = 0;

    /* Only a bad unit number is rejected here; see open() for why an empty
     * drive must not be treated as an absent one. */
    if (u == NULL || u->unit_num >= NUM_FLOPPY_UNITS) {
        io->io_Error = IOERR_BADADDRESS;
        return io->io_Error;
    }

    if (io->io_Error == IOERR_ABORTED) {
        return io->io_Error;
    }

    dstr_kv("FLP: begin_io unit", (long)u->unit_num,
            (unsigned long)io->io_Command, 0);

    switch (io->io_Command) {
        case NSCMD_DEVICEQUERY: {
            struct NSDeviceQueryResult *res = (struct NSDeviceQueryResult *)iotd->iotd_Req.io_Data;
            res->DevQueryFormat = 0;
            res->SizeAvailable = 16;
            res->DeviceType = NSDEVTYPE_TRACKDISK;
            res->DeviceSubType = 0;
            res->SupportedCommands = ns_support;
            iostd->io_Actual = 16;
            return 0;
        }

        case CMD_CLEAR:
            DUMMYCMD;
        case CMD_UPDATE: {
            /*
             * AmigaOS sends CMD_UPDATE to devices on its own initiative, and for
             * a removable device this is the filesystem handler asking "am I
             * still looking at the disk I had?". The reply it acts on is the
             * ERROR code: TDERR_DiskChanged -- whose own comment in trackdisk.h
             * reads "no disk in the drive" -- means "this is not the disk you
             * had" and makes the handler re-examine the volume.
             *
             * This case used to run the sync below and then fall through into
             * TD_PROTSTATUS, so it answered with the write-protect flag and no
             * error at all: "same disk, carry on". The handler therefore never
             * re-examined anything, the "please insert volume" requester never
             * cleared, and a disk mounted from the menu stayed invisible however
             * many times Retry was pressed.
             *
             * The ARM keeps its own per-unit counter, bumped on every mount and
             * eject, so when it moves the media changed: remember it, publish it
             * in change_num (what TD_CHANGENUM reports) and wake whoever
             * registered TD_ADDCHANGEINT.
             */
            uint32_t arm_change, inserted;
            WRITELONG(PIFLP_CMD_DRVNUM, u->unit_num);
            READLONG(PIFLP_CMD_CHANGE, arm_change);
            READLONG(PIFLP_CMD_DISKINSERTED, inserted);
            /* a=arm_change, b=ours */
            dstr_kv("FLP: CMD_UPDATE unit", (long)u->unit_num,
                    (unsigned long)arm_change, (unsigned long)u->change_num);
            if (arm_change != u->change_num) {
                u->change_num = arm_change;
                u->change_pending = 1;
                pifloppy_cause_change_int(u);
            }
            iostd->io_Actual = 0;
            if (u->change_pending || !inserted) {
                u->change_pending = 0;      /* reported: consumed */
                err = TDERR_DiskChanged;
            }
            break;
        }
        case TD_PROTSTATUS:
            iostd->io_Actual = u->read_only ? 1 : 0;
            break;
        case TD_CHANGENUM:
            iostd->io_Actual = u->change_num;
            break;
        case TD_REMOVE:
            /*
             * The obsolete "notify when the disk changes" (TD_ADDCHANGEINT is the
             * modern one). io_Data is a struct Interrupt *, it gets stashed here
             * and caused on every change, and the request itself is answered right
             * away -- the same thing trackdisk.device and diskimage.device do.
             *
             * Parking the request instead (as this did for a while) is not what
             * callers expect: they would get no reply at all and sit waiting for
             * an answer that never comes.
             */
            u->change_int_obsolete = (struct Interrupt *)((struct IOExtTD *)io)->iotd_Req.io_Data;
            dstr_kv("FLP: TD_REMOVE unit", (long)u->unit_num,
                    (unsigned long)(uintptr_t)u->change_int_obsolete, 0);
            iostd->io_Actual = 0;
            break;
        case TD_CHANGESTATE: {
            /*
             * Live, and it keeps our change counter in step with the ARM's:
             * asking "is there a disk?" is exactly the moment where a change may
             * have happened (see CMD_UPDATE for the why). Returning the state
             * while reporting a stale TD_CHANGENUM is what made the filesystem
             * believe the media had not changed.
             */
            uint32_t inserted, arm_change;
            WRITELONG(PIFLP_CMD_DRVNUM, u->unit_num);
            READLONG(PIFLP_CMD_DISKINSERTED, inserted);
            READLONG(PIFLP_CMD_CHANGE, arm_change);
            /* a=inserted, b=arm_change */
            dstr_kv("FLP: CHANGESTATE unit", (long)u->unit_num,
                    (unsigned long)inserted, (unsigned long)arm_change);
            if (arm_change != u->change_num) {
                u->change_num = arm_change;
                u->change_pending = 1;
            }
            iostd->io_Actual = inserted ? 0 : 1;  // 0=disk in, 1=no disk
            break;
        }
        case TD_GETDRIVETYPE:
            // Return drive type - all floppy drives are direct access
            iostd->io_Actual = DG_DIRECT_ACCESS;
            break;

        case TD_MOTOR:
            iostd->io_Actual = u->motor;
            u->motor = iostd->io_Length ? 1 : 0;
            // Motor on/off via FPGA register
            WRITELONG(PIFLP_CMD_DRVNUMX, u->unit_num);
            WRITELONG(PIFLP_CMD_MOTOR, u->motor);
            break;

        case TD_SEEK:
            // Seek to track - for ADF this is just updating position
            WRITELONG(PIFLP_CMD_DRVNUMX, u->unit_num);
            WRITELONG(PIFLP_CMD_TRACK, iostd->io_Offset);
            break;

        case TD_GETGEOMETRY: {
            struct DriveGeometry *res = (struct DriveGeometry *)iostd->io_Data;
            WRITELONG(PIFLP_CMD_DRVNUMX, u->unit_num);
            res->dg_SectorSize = get_blocksize(u->unit_num);
            res->dg_TotalSectors = get_blocks(u->unit_num);
            /* Live, not the boot snapshot: the disk may have been mounted from
             * the menu after the machine came up. */
            u->c = get_cylinders(u->unit_num);
            u->h = get_heads(u->unit_num);
            u->s = get_secpertrack(u->unit_num);
            res->dg_Cylinders = u->c;
            res->dg_CylSectors = u->s * u->h;
            res->dg_Heads = u->h;
            res->dg_TrackSectors = u->s;
            res->dg_BufMemType = MEMF_PUBLIC;
            res->dg_DeviceType = DG_DIRECT_ACCESS;
            res->dg_Flags = DGF_REMOVABLE;
            return 0;
        }

        case TD_EJECT:
            debug("Z3660_Floppy: TD_EJECT unit %d\n", u->unit_num);
            WRITELONG(PIFLP_CMD_DRVNUMX, u->unit_num);
            WRITELONG(PIFLP_CMD_EJECT, u->unit_num);
            u->change_num++;
            u->disk_inserted = 0;
            u->read_only = 1;
            pifloppy_cause_change_int(u);
            break;

        case TD_ADDCHANGEINT:
            /*
             * Parked on purpose and never replied here: what the caller waits
             * for is not this request coming back but the Interrupt it handed us
             * in io_Data being caused when the media changes (same as
             * trackdisk.device and diskimage.device do it). It stays registered
             * until TD_REMCHANGEINT.
             */
            dstr_kv("FLP: ADDCHANGEINT unit", (long)u->unit_num,
                    (unsigned long)(uintptr_t)((struct IOExtTD *)io)->iotd_Req.io_Data, 0);
            Forbid();
            Enqueue(&u->change_int, &((struct IOExtTD *)io)->iotd_Req.io_Message.mn_Node);
            Permit();
            return IOERR_NOCMD;  // Special: begin_io will not reply this

        case TD_REMCHANGEINT: {
            /*
             * Matched by io_Data, the way diskimage.device does it: the caller
             * may well send this on a different IORequest than the one it
             * registered with, and Remove() on a node that is not in the list
             * would corrupt it.
             */
            struct Interrupt *want = (struct Interrupt *)((struct IOExtTD *)io)->iotd_Req.io_Data;
            struct Node *n;
            Forbid();
            for (n = u->change_int.lh_Head; n->ln_Succ != NULL; n = n->ln_Succ) {
                struct IOExtTD *p = (struct IOExtTD *)((char *)n
                        - (offsetof(struct IOExtTD, iotd_Req)
                           + offsetof(struct IORequest, io_Message)
                           + offsetof(struct Message, mn_Node)));
                if ((struct Interrupt *)p->iotd_Req.io_Data == want) {
                    Remove(n);
                    break;
                }
            }
            Permit();
            break;
        }

        case TD_FORMAT:
        case TD_FORMAT64:
        case NSCMD_TD_FORMAT64:
        case TD_READ64:
        case NSCMD_TD_READ64:
        case TD_WRITE64:
        case NSCMD_TD_WRITE64:
        case CMD_WRITE:
        case CMD_READ:
            err = pifloppy_rw(u, io);
            break;

        default:
            debug("Z3660_Floppy: unknkown cmd %d\n", io->io_Command);
            err = IOERR_NOCMD;
            break;
    }

    return err;
}
#undef DUMMYCMD

/*
 * Tell everyone registered on this unit that the media changed, by Cause()ing
 * the Interrupt each listener handed us in io_Data. Called on every insert and
 * eject (from the polling task and from TD_EJECT).
 *
 * Two things here follow trackdisk.device and diskimage.device on purpose, and
 * both were wrong before:
 *
 *  - The parked TD_ADDCHANGEINT requests are NOT replied. What the caller waits
 *    for is its own Interrupt being caused, not the request coming back: replying
 *    it signals the request's reply port, which is not the signal the caller is
 *    sitting on, so it never woke up. That is why a mount made from the menu
 *    produced "poll saw change" on the ARM side and then nothing at all.
 *
 *  - Listeners stay registered until TD_REMCHANGEINT. The old version drained the
 *    list on the first change, so the second mount or eject had nobody left to
 *    tell.
 */
void pifloppy_cause_change_int(struct pifloppy_unit *u)
{
    struct Node *node;

    Forbid();
    for (node = u->change_int.lh_Head; node->ln_Succ != NULL; node = node->ln_Succ) {
        struct IOExtTD *p = (struct IOExtTD *)((char *)node
                - (offsetof(struct IOExtTD, iotd_Req)
                   + offsetof(struct IORequest, io_Message)
                   + offsetof(struct Message, mn_Node)));
        if (p->iotd_Req.io_Data != NULL)
            Cause((struct Interrupt *)p->iotd_Req.io_Data);
    }
    if (u->change_int_obsolete != NULL)
        Cause(u->change_int_obsolete);
    Permit();
}

static uint32_t device_vectors[] = {
    (uint32_t)open,
    (uint32_t)close,
    (uint32_t)expunge,
    0,  // extFunc not used
    (uint32_t)begin_io,
    (uint32_t)abort_io,
    (uint32_t)-1
};

const uint32_t auto_init_tables[4] = {
    sizeof(struct Library),
    (uint32_t)device_vectors,
    0,
    (uint32_t)init_device
};