**
** Sample autoboot code fragment
**
** These are the calling conventions for the Diag routine
**
** A7 -- points to at least 2K of stack
** A6 -- ExecBase
** A5 -- ExpansionBase
** A3 -- your board's ConfigDev structure
** A2 -- Base of diag/init area that was copied
** A0 -- Base of your board
**
** Your Diag routine should return a non-zero value in D0 for success.
** If this value is NULL, then the diag/init area that was copied
** will be returned to the free memory pool.
**

    INCLUDE "exec/types.i"
    INCLUDE "exec/nodes.i"
    INCLUDE "exec/resident.i"
    INCLUDE "libraries/configvars.i"


    ; LVO's resolved by linking with library amiga.lib
;    XREF   _LVOFindResident

ROMINFO         EQU   0
ROMOFFS         EQU   $6000

* ROMINFO defines whether you want the AUTOCONFIG information in
* the beginning of your ROM (set to 0 if you instead have PALS
* providing the AUTOCONFIG information instead)
*
* ROMOFFS is the offset from your board base where your ROMs appear.
* Your ROMs might appear at offset 0 and contain your AUTOCONFIG
* information in the high nibbles of the first $40 words ($80 bytes).
* Or, your autoconfig ID information may be in a PAL, with your
* ROMs possibly being addressed at some offset (for example $2000)
* from your board base.  This ROMOFFS constant will be used as an
* additional offset from your configured board address when patching
* structures which require absolute pointers to ROM code or data.

*----- We'll store Version and Revision in serial number
VERSION         EQU   37     ; also the high word of serial number
REVISION        EQU   1      ; also the low word of serial number

* See the Addison-Wesley Amiga Hardware Manual for more info.
    
MANUF_ID        EQU   2011   ; CBM assigned (2011 for hackers only)
PRODUCT_ID      EQU   1      ; Manufacturer picks product ID

BOARDSIZE       EQU   $10000 ; How much address space board decodes
SIZE_FLAG       EQU   3      ; Autoconfig 3-bit flag for BOARDSIZE
                             ;   0=$800000(8meg)  4=$80000(512K)
                             ;   1=$10000(64K)    5=$100000(1meg)
                             ;   2=$20000(128K)   6=$200000(2meg)
                             ;   3=$40000(256K)   7=$400000(4meg)
                CODE

; dos stuff
* -174 verificado ensayando con el propio NDK del toolchain:
*   INCLUDE "dos/dos_lib.i" + dc.l _LVODeviceProc  ->  -174
DeviceProc      EQU -174

; Exec stuff
AllocMem        EQU -198
InitResident    EQU -102
FindResident    EQU -96
OpenLibrary     EQU -552
CloseLibrary    EQU -414
OpenResource    EQU -$1F2
AddResource     EQU -$1E6

; Expansion stuff
MakeDosNode     EQU -144
AddDosNode      EQU -150
AddBootNode     EQU -36

; PiSCSI stuff
PiSCSI_OFFSET   EQU $2000
PiSCSIAddr1     EQU   $20
PiSCSIAddr2     EQU   $24
PiSCSIAddr3     EQU   $28
PiSCSIAddr4     EQU   $2C
PiSCSIDebugMe   EQU   $30
PiSCSIDriver    EQU   $50
PiSCSINextPart  EQU   $54
PiSCSIGetPart   EQU   $58
PiSCSIGetPrio   EQU   $5C
PiSCSIGetFS     EQU   $70
PiSCSINextFS    EQU   $74
PiSCSICopyFS    EQU   $78
PiSCSIFSSize    EQU   $7C
PiSCSISetFSH    EQU   $80
PiSCSIDbgMsg    EQU $1000
PiSCSIDbg1      EQU $1010
PiSCSIDbg2      EQU $1014
PiSCSIDbg3      EQU $1018
PiSCSIDbg4      EQU $101C
PiSCSIDbg5      EQU $1020
PiSCSIDbg6      EQU $1024
PiSCSIDbg7      EQU $1028
PiSCSIDbg8      EQU $102C

*******  RomStart  ***************************************************
**********************************************************************

RomStart:

*******  DiagStart  **************************************************
DiagStart:  ; This is the DiagArea structure whose relative offset from
            ; your board base appears as the Init Diag vector in your
            ; autoconfig ID information.  This structure is designed
            ; to use all relative pointers (no patching needed).
            dc.b     DAC_WORDWIDE+DAC_CONFIGTIME    ; da_Config
            dc.b     0                              ; da_Flags
            dc.w     EndCopy-DiagStart              ; da_Size
            dc.w     DiagEntry-DiagStart            ; da_DiagPoint
            dc.w     BootEntry-DiagStart            ; da_BootPoint
            dc.w     DevName-DiagStart              ; da_Name
            dc.w     0                              ; da_Reserved01
            dc.w     0                              ; da_Reserved02

*******  Resident Structure  *****************************************
Romtag:
            dc.w     RTC_MATCHWORD      ; UWORD RT_MATCHWORD
rt_Match:   dc.l     Romtag-DiagStart   ; APTR  RT_MATCHTAG
rt_End:     dc.l     EndCopy-DiagStart  ; APTR  RT_ENDSKIP
            dc.b     RTW_COLDSTART      ; UBYTE RT_FLAGS
            dc.b     VERSION            ; UBYTE RT_VERSION
            dc.b     NT_DEVICE          ; UBYTE RT_TYPE
            dc.b     20                 ; BYTE  RT_PRI
rt_Name:    dc.l     DevName-DiagStart  ; APTR  RT_NAME
rt_Id:      dc.l     IdString-DiagStart ; APTR  RT_IDSTRING
rt_Init:    dc.l     Init-RomStart      ; APTR  RT_INIT

            dc.b     '$VER '
******* Strings referenced in Diag Copy area  ************************
* ---------------------------------------------------------------------------
* PIFLP_IN_ROM -- whether the floppy driver sits in the ROM image at all.
*   1 (default)  both drivers, as in v1.6
*   0            SCSI only, i.e. the v1.5 layout
* PIFLP_LOAD -- whether the boot loader actually loads and relocates it.
*     make PIFLP_IN_ROM=0                 SCSI only, 16 KB (v1.5)
*     make PIFLP_IN_ROM=1 PIFLP_LOAD=0    floppy in the ROM, nothing loads it
*     make PIFLP_IN_ROM=1                 floppy in the ROM and loaded (v1.6)
* Set from rom_config.mk / the Makefile, never by hand.
* ---------------------------------------------------------------------------
        IFND    PIFLP_IN_ROM
PIFLP_IN_ROM    SET     0
        ENDC
        IFND    PIFLP_LOAD
PIFLP_LOAD      SET     PIFLP_IN_ROM
        ENDC

DevName:    dc.b     'z3660_scsi.device',0                      ; Name string
IdString    dc.b     'Z3660 SCSI v1.6',0   ; Id string

DosName:        dc.b     'dos.library',0                ; DOS library name
ExpansionName:  dc.b     'expansion.library',0
LibName_scsi:   dc.b     'z3660_scsi.device',0
LibName_floppy: dc.b     'z3660_floppy.device',0

DosDevName: dc.b     'ZHD',0        ; dos device name for MakeDosNode()
                                    ;   (dos device will be ABC:)

            ds.w     0              ; word align

*******  PiFLP register map  *****************************************
* The floppy registers live INSIDE the same register window the SCSI
* boot ROM uses (board base + PiSCSI_OFFSET). The ARM splits that
* window by offset: 0x400..0x600 goes to handle_pifloppy_*, everything
* else to handle_piscsi_* (see rtg.c). a5 already points at
* board base + PiSCSI_OFFSET, so the offsets below are used as-is:
* they are window-absolute, and adding 0x400 on top would push
* them out of the floppy range (and into the SCSI one).
*
* PiFLP_DRIVER is where we hand the ARM the address it must copy and
* relocate the floppy driver into, exactly like PiSCSIDriver does for
* the SCSI one. GETPART/GETPRIO/NEXTPART walk the per-slot MakeDosNode
* packets the ARM built while handling that same write.
PiFLP_DRIVER    EQU   $48C
PiFLP_GETPART   EQU   $490
PiFLP_GETPRIO   EQU   $494
PiFLP_NEXTPART  EQU   $498
PiFLP_SETFSH    EQU   $49C

*******  DiagEntry  **************************************************
**********************************************************************
*
*   success = DiagEntry(BoardBase,DiagCopy, configDev)
*   d0                  a0        a2        a3
*
*   Called by expansion architecture to relocate any pointers
*   in the copied diagnostic area.   We will patch the romtag.
*   If you have pre-coded your MakeDosNode packet, BootNode,
*   or device initialization structures, they would also need
*   to be within this copy area, and patched by this routine.
*
**********************************************************************

            align 2
DiagEntry:
            lea     cardbase(pc),a1
            move.l  a0,d0
            add.l   #PiSCSI_OFFSET,d0
            move.l  d0,(a1)
            move.l  cardbase(pc),a1
*            move.l  #$50002000,a1
            move.l  #1,PiSCSIDebugMe(a1)
            move.l  a3,PiSCSIAddr1(a1)

            lea     patchTable-RomStart(a0),a1   ; find patch table
            adda.l  #ROMOFFS,a1                  ; adjusting for ROMOFFS

* Patch relative pointers to labels within DiagCopy area
* by adding Diag RAM copy address.  These pointers were coded as
* long relative offsets from base of the DiagArea structure.
*
dpatches:
            move.l  a2,d1           ;d1=base of ram Diag copy
dloop:
            move.w  (a1)+,d0        ;d0=word offs. into Diag needing patch
            bmi.s   bpatches        ;-1 is end of word patch offset table
            add.l   d1,0(a2,d0.w)   ;add DiagCopy addr to coded rel. offset
            bra.s   dloop

* Patches relative pointers to labels within the ROM by adding
* the board base address + ROMOFFS.  These pointers were coded as
* long relative offsets from RomStart.
*
bpatches:
            move.l  a0,d1           ;d1 = board base address
            add.l   #ROMOFFS,d1     ;add offset to where your ROMs are
rloop:
            move.w  (a1)+,d0        ;d0=word offs. into Diag needing patch
            bmi.s   endpatches       ;-1 is end of patch offset table
            add.l   d1,0(a2,d0.w)    ;add ROM address to coded relative offset
            bra.s   rloop

endpatches:
            moveq.l #1,d0           ; indicate "success"
            rts


*******  BootEntry  **************************************************
**********************************************************************

            align 2
BootEntry:
            move.l  cardbase(pc),a1
*            move.l  #$50002000,a1
            move.l  #2,PiSCSIDebugMe(a1)

            lea     DosName(PC),a1        ; 'dos.library',0
            jsr     FindResident(a6)      ; find the DOS resident tag
            move.l  d0,a0                 ; in order to bootstrap
            move.l  RT_INIT(A0),a0        ; set vector to DOS INIT
            jsr     (a0)                  ; and initialize DOS
            rts
cardbase:   dc.l    0

*
* End of the Diag copy area which is copied to RAM
*
EndCopy:
*************************************************************************

*************************************************************************
*
*   Beginning of ROM driver code and data that is accessed only in
*   the ROM space.  This must all be position-independent.
*

patchTable:
* Word offsets into Diag area where pointers need Diag copy address added
            dc.w   rt_Match-DiagStart
            dc.w   rt_End-DiagStart
            dc.w   rt_Name-DiagStart
            dc.w   rt_Id-DiagStart
            dc.w   -1

* Word offsets into Diag area where pointers need boardbase+ROMOFFS added
            dc.w   rt_Init-DiagStart
            dc.w   -1

*******  Romtag InitEntry  **********************************************
*************************************************************************

            align 2
Init:       ; After Diag patching, our romtag will point to this
            ; routine in ROM so that it can be called at Resident
            ; initialization time.
            ; This routine will be similar to a normal expansion device
            ; initialization routine, but will MakeDosNode then set up a
            ; BootNode, and Enqueue() on eb_MountList.
            ;
            movem.l a5-a6,-(a7)           ; Push A6 to stack
            jsr     get_boardbase
            move.w  #$00B8,$dff09a        ; Disable interrupts during init
            move.l  #3,PiSCSIDebugMe(a5)

            move.l  #11,PiSCSIDebugMe(a5)
            movea.l 4,a6
            lea     LibName_scsi(pc),a1
            jsr     FindResident(a6)
            jsr     get_boardbase
            move.l  #10,PiSCSIDebugMe(a5)
            cmp.l   #0,d0
            bne.s   SkipDriverLoad        ; Library is already loaded, jump straight to partitions

            move.l  #4,PiSCSIDebugMe(a5)
            movea.l 4,a6
            move.l  #$40000,d0
            moveq   #0,d1
            jsr     AllocMem(a6)          ; Allocate memory for the PiStorm to copy the driver to

            jsr     get_boardbase
            move.l  d0,PiSCSIDriver(a5)   ; Copy the PiSCSI driver to allocated memory and patch offsets

            move.l  #5,PiSCSIDebugMe(a5)
            move.l  d0,a1
            move.l  #0,d1
            movea.l 4,a6
            add.l   #$028,a1              ; points to RTC_MATCHWORD of z3660_scsi.device, it is compiler dependent
            jsr     InitResident(a6)      ; Initialize the PiSCSI driver

SkipDriverLoad:
            jsr     get_boardbase
            move.l  #9,PiSCSIDebugMe(a5)
        IF      PIFLP_LOAD
            bra.w   LoadFloppyDriver
        ELSE
* PIFLP_LOAD=0: nothing asks the ARM to copy a floppy driver, exactly the path
* the SCSI-only v1.5 ROM took. The code below stays assembled, just not entered.
            bra.w   LoadFileSystems
        ENDC

FSLoadExit:
            lea     ExpansionName(pc),a1
            moveq   #0,d0
            jsr     OpenLibrary(a6)       ; Open expansion.library to make this work, somehow
            move.l  d0,a6

            jsr     get_boardbase
            move.l  #7,PiSCSIDebugMe(a5)

*  ★ Los nodos ADF van PRIMERO.
*
*  No es un capricho de orden: dos.library, al arrancar, recorre eb_MountList
*  y ENCADENA los DeviceNode de las boot nodes por dn_Next (doslib.asm); el
*  encadenado empieza en la cabeza de la lista y se para en cuanto encuentra
*  un nodo sin bn_DeviceNode o llega al final. Despues, cli_init.c recorre esa
*  cadena y llama a startup() para cada nodo, y startup() es quien acaba
*  llamando a deviceproc() -> arranca el handler del filesystem.
*
*  Un nodo que se queda fuera de esa cadena NO pasa nunca por startup(): se
*  queda en la lista de DOS sin tarea (el nombre se conoce, el requester sale,
*  y no lo abre nadie jamas). Que es exactamente lo que se media con las
*  unidades ADF mientras se anadian las ultimas, despues del SCSI.
*
*  Ademas, yendo primero el nodo llega a startup() SIN seglist, y ahi aplica su
*  regla por defecto: un DosType DOS0..DOS127 recibe el filesystem de la ROM
*  (syssegl[6]), que es un FFS y lee los ADF perfectamente. Justo lo que hace
*  una disquetera de verdad.
*
*  ★★ PRUEBA (reversible): NO se crean los nodos ADF.
*
*  Se salta el recorrido entero. Con esto las unidades ADF0..ADF7 no existen
*  para DOS: desaparecen del tabulador. Es el coste asumido de la medida.
*
*  Que se mide: si "Mount ADF0:" a mano vuelve a montar el volumen. Antes de
*  crear los nodos al arrancar, ese Mount era quien creaba el nodo Y arrancaba
*  el handler, con la imagen ya dentro de la unidad, y montaba. Ahora el nodo
*  ya existe (con su handler arrancado al principio, con la unidad vacia y sin
*  nadie que lo reinicie), Mount contesta "ya esta montada" y no monta nunca.
*
*  Si el volumen vuelve, el arreglo definitivo es crear el nodo en el momento
*  de insertar la imagen, no al arrancar.
*
*  (La prueba termino: el nodo se vuelve a crear. Lo que cambia ahora es d1,
*  mas abajo: sin ADNF_STARTPROC el handler no se arranca por adelantado.)
            bra.w   FloppyPartitionLoop

PartitionLoop:
            jsr     get_boardbase
            move.l  PiSCSIGetPart(a5),d0  ; Get the available partition in the current slot
            beq.w   EndPartitions         ; If the next partition returns 0, there's no additional partitions
            move.l  d0,a0
            jsr     MakeDosNode(a6)
            jsr     get_boardbase
            move.l  d0,PiSCSISetFSH(a5)
            move.l  d0,a0
            move.l  PiSCSIGetPrio(a5),d0
            move.l  #0,d1
            move.l  PiSCSIAddr1(a5),a1
            jsr     AddBootNode(a6)
            jsr     get_boardbase
            move.l  #1,PiSCSINextPart(a5) ; Switch to the next partition
            bra.w   PartitionLoop

**********************************************************************
*   Floppy / ADF driver
**********************************************************************
*   Mirrors the SCSI driver load above, but through the floppy register
*   register block: the ARM routes offsets 0x400..0x600 there and
*   the rest to the SCSI (see rtg.c), so no new window is needed.
*
*   AllocMem + PiFLP_DRIVER write hands the ARM the address it must
*   copy and relocate the driver into; InitResident then starts it on
*   the copy. The RTC_MATCHWORD sits $28 bytes in, same compiler layout
*   as the SCSI driver.
*
*   Runs here, in Init, while a6 is still exec.library, exactly like the
*   SCSI block: the DosNode walk below needs expansion.library instead,
*   which FSLoadExit opens later.
LoadFloppyDriver:
            movea.l 4,a6
            lea     LibName_floppy(pc),a1
            jsr     FindResident(a6)
            tst.l   d0
            bne.w   LoadFileSystems       ; already resident, nothing to do

            movea.l 4,a6
            move.l  #$40000,d0            ; 256 KB, same as the SCSI driver
            moveq   #0,d1
            jsr     AllocMem(a6)
            tst.l   d0
            beq.w   LoadFileSystems       ; out of memory: skip the floppy

            move.l  d0,a2                 ; keep the destination
            jsr     get_boardbase
            move.l  a2,PiFLP_DRIVER(a5)

            movea.l 4,a6
            movea.l a2,a1
            add.l   #$028,a1              ; RTC_MATCHWORD of z3660_floppy.device
            jsr     InitResident(a6)

            bra.w   LoadFileSystems

**********************************************************************
*   Floppy / ADF units
**********************************************************************
*   Walk the per-slot MakeDosNode packets the ARM built while handling
*   PiFLP_DRIVER: GETPART returns the packet or 0 when done, GETPRIO
*   its boot priority. Reached from EndPartitions once
*   expansion.library is open in a6, so MakeDosNode/AddBootNode work.
*
*   The packets exist even for slots with no ADF mounted (the disk flag
*   is clear): the units have to exist at boot, mounting happens later
*   and on request, from the menu. That is the whole point of creating
*   the DosNodes here instead of when a disk is inserted.
FloppyPartitionLoop:
            jsr     get_boardbase
            move.l  PiFLP_GETPART(a5),d0
            beq.w   FloppyUnitsDone       ; no more slots, leave a6 = expansion
            move.l  d0,a0                 ; a0 = MakeDosNode packet
            move.l  a6,-(a7)              ; MakeDosNode expects expansion in a6
            jsr     MakeDosNode(a6)
            move.l  (a7)+,a6
            jsr     get_boardbase
            move.l  d0,PiFLP_SETFSH(a5)   ; hand the node to the ARM so it can put a
                                          ; file system in it: it writes in the
                                          ; handler it loaded from the hard disk's
                                          ; RDB and relocated, which is what the
                                          ; SCSI loop does with PiSCSISetFSH.
                                          ; Without this the node reaches
                                          ; dos.library with no handler, it is not
                                          ; discarded loudly, it is simply never
                                          ; opened, and the volume never mounts at
                                          ; boot. Reached from EndPartitions, so
                                          ; the file system is already relocated by
                                          ; the time the SCSI loop has run.
            move.l  d0,a0                 ; a0 = boot node
            move.l  PiFLP_GETPRIO(a5),d0  ; -128: mountable, never a boot candidate
            move.l  #0,d1                 ; SIN ADNF_STARTPROC: que DOS NO arranque el
                                          ; handler ahora. Ver la nota de abajo.
            move.l  #0,a1                 ; sin ConfigDev: no es candidato a arranque

* ---------------------------------------------------------------------------
* *** CORTADO OTRA VEZ (y esta vez con la medida delante) ***
*
* NO RESTAURAR EL AddBootNode DE AQUI. Esta es la segunda vez que se prueba.
*
* Estado 1 (115c567, este bloque comentado): el 060 arranca, las unidades NO
*   existen al arrancar, y las monta el driver cuando el usuario elige un ADF en
*   el menu del PIP. Es lo que el usuario quiere.
*
* Estado 2 (f4175b9, con el jsr puesto): el 060 tambien arranca, las unidades
*   aparecen ya al arrancar... y el montaje desde el menu DEJA DE FUNCIONAR.
*   Medido por el usuario: "en z3660_emu no se montan las unidades desde el menu
*   PIP". Ademas salen ocho requesters "inserte el volumen ADFn:" al arrancar.
*
* El porque esta escrito en el skill z3660-adf-menu-pip, y es una regla, no una
* teoria: **nodo pre-creado al arrancar = montaje roto**. El boot ROM lo encola en
* la MountList, la pasada de montaje de DOS lo arranca con la unidad VACIA, falla,
* y el nodo queda marcado como "ya intentado": a partir de ahi ni dir adfn: ni
* Mount adfn: vuelven a mirarlo. El montaje real lo hace el driver (su Process:
* RemDosEntry + MakeDosEntry + AddDosEntry + DeviceProc), y necesita encontrar la
* unidad SIN nodo previo.
*
* O sea: los requesters NO se arreglan cambiandole el filesystem al nodo (se probo:
* de_DosType=0 + dn_Type=0 los quita, y de paso deja el montaje roto). Se arreglan
* NO CREANDO EL NODO. Y las unidades aparecen cuando el driver las crea al montar.
*
* El paquete (PiFLP_GETPART / MakeDosNode / PiFLP_SETFSH) se sigue construyendo y
* descartando: es barato y mantiene viva la via por si algun dia hace falta.
* ---------------------------------------------------------------------------
*            jsr     AddBootNode(a6)

*  That last call is AddDosNode(-128, ADNF_STARTPROC, node), which is
*  AddBootNode(pri, flags, node, NULL), and it is exactly what Toni Wilen's
*  mounter does for a partition that is not bootable:
*
*      bootPri = (pb_Flags & PBFF_BOOTABLE) ? de.de_BootPri : -128;
*      if (!md->DOSBase && bootPri > -128)
*          AddBootNode(bootPri, ADNF_STARTPROC, dn, md->configDev);
*      else
*          AddDosNode(bootPri, ADNF_STARTPROC, dn);          // -> ConfigDev = NULL
*
*  Two things matter and we had both wrong:
*
*  ★ CORREGIDO: la nota de abajo defendia pasar ADNF_STARTPROC. Es un error, y
*  era mio. Con la bandera puesta, AddBootNode llama a DeviceProc("ADFn:") en
*  ese mismo instante -- al arrancar, con las ocho unidades todavia vacias. El
*  handler arranca, abre la unidad (de ahi los "FLP: open OK unit 0..7" del
*  log), no encuentra disco, y se queda sin volumen y SIN registrarse para el
*  aviso de cambio. Cuando despues se mete una imagen, el cambio se detecta
*  pero no hay a quien despertar: el volumen no aparece nunca.
*
*  Sin la bandera el nodo existe igual (los nombres ADFn: siguen ahi), pero el
*  handler no se arranca por adelantado: DOS lo arranca la primera vez que se
*  accede a la unidad, que es cuando ya hay disco dentro. Es exactamente el
*  mecanismo de DF0:, y el mismo que hacia el "Mount ADF0:" a mano.
*
*  ---- nota anterior, conservada ----
*
*  ADNF_STARTPROC. This loop runs from FSLoadExit, inside strap's own boot
*  sequence, by which time strap has already picked its boot device and
*  expansion.library has EBF_DOSFLAG set. So AddBootNode takes its "DOS is
*  already up" branch: it does AddDosEntry(deviceNode) and then, only if
*  ADNF_STARTPROC is set, DeviceProc("ADFn:") to start the handler. With
*  d1 = 0 nothing started it: the node sat in the DOS list with no task, which
*  is why "dir adf0:" knew the volume name and asked for it, and why nothing
*  ever opened the unit. The deferred mount then answered "Found in DOS list,
*  nothing to do". Passing the flag is what starts the file system, the same
*  thing a manual "Mount ADF0:" did.
*
*  No ConfigDev. A node hung off a ConfigDev is a boot candidate; with NULL it
*  is only a volume to mount. The boot node for the ADFs is already -128 for
*  that reason.
            jsr     get_boardbase
            move.l  #1,PiFLP_NEXTPART(a5)
            bra.w   FloppyPartitionLoop

FloppyUnitsDone:
            jsr     get_boardbase
            move.l  #8,PiSCSIDebugMe(a5)
            ; Unidades ADF dentro. Ahora las particiones del SCSI. El epilogo
            ; (cerrar expansion.library, interrupciones, pop y rts) vive ahora
            ; en EndPartitions, porque tiene que ejecutarse UNA sola vez, al
            ; final de todo: Init hizo un unico push de a5-a6.
            bra.w   PartitionLoop

get_boardbase:
            move.l  d0,-(a7)
            lea     RomStart(pc),a5
            move.l  a5,d0
            and.l   #$FFFF0000,d0
            add.l   #PiSCSI_OFFSET,d0
            move.l  d0,a5
            move.l  (a7)+,d0
*            move.l  #$50002000,a5
            rts
EndPartitions:
            jsr     get_boardbase
            move.l  #9,PiSCSIDebugMe(a5)
            ; Las dos listas estan dentro (primero los ADF, luego el SCSI).
            ; Este es el epilogo, y tiene que ser el unico: CloseLibrary toma
            ; la libreria a cerrar en a1 y exec.library en a6 (la salida
            ; original del SCSI hacia exactamente esto), y el movem.l (a7)+
            ; empareja con el unico push de a5-a6 que hizo Init.
            move.l  a6,a1
            movea.l 4,a6
            jsr     CloseLibrary(a6)      ; release expansion.library
            jsr     get_boardbase
            move.w  #$80B8,$dff09a        ; Re-enable interrupts
            moveq.l #1,d0                 ; indicate "success"
            movem.l (a7)+,a5-a6           ; Pop A5-A6 (matches Init's push)
            rts

            align 4
FileSysName:    dc.b    'FileSystem.resource',0
FileSysCreator: dc.b    'Z3660',0

            align 4
CurFS:      dc.l    $0
FSResource: dc.l    $0

            align 2
LoadFileSystems:
            movem.l d0-d7/a0-a6,-(sp)     ; Push registers to stack
            jsr     get_boardbase
            move.l  #30,PiSCSIDebugMe(a5)
            lea     FileSysName(pc),a1
            jsr     OpenResource(a6)
            tst.l   d0
            bne     FSRExists

            jsr     get_boardbase
            move.l  #33,PiSCSIDebugMe(a5) ; FileSystem.resource isn't open, create it
            lea     FSRes(pc),a1
            move.l  a1,-(a7)
            jsr     AddResource(a6)
            move.l  (a7)+,a0
            move.l  a0,d0

FSRExists:  
            jsr     get_boardbase
            move.l  d0,PiSCSIAddr2(a5)    ; PiSCSIAddr2 is now FileSystem.resource
            move.l  #31,PiSCSIDebugMe(a5)
            move.l  PiSCSIAddr2(a5),a0
            move.l  PiSCSIGetFS(a5),d0
            cmp.l   #0,d0
            beq.w   FSDone
            move.l  d0,d7

FSNext:     
            jsr     get_boardbase
            move.l  #45,PiSCSIDebugMe(a5)
            lea     fsr_FileSysEntries(a0),a0
            move.l  a0,d2
            move.l  LH_HEAD(a0),d0
            beq.w   NoEntries

FSLoop:     
            jsr     get_boardbase
            move.l  #34,PiSCSIDebugMe(a5)
            move.l  d0,a1
            move.l  #35,PiSCSIDebugMe(a5)
            cmp.l   fse_DosType(a1),d7
            move.l  #36,PiSCSIDebugMe(a5)
            beq.w   AlreadyLoaded
            move.l  #37,PiSCSIDebugMe(a5)
            move.l  LN_SUCC(a1),d0
            bne.w   FSLoop
            move.l  #390,PiSCSIDebugMe(a5)
            bra.w   NoEntries

            align 2
NoEntries:  
            jsr     get_boardbase
            move.l  #39,PiSCSIDebugMe(a5)
            move.l  PiSCSIFSSize(a5),d0
            move.l  #40,PiSCSIDebugMe(a5)
            move.l  #0,d1
            move.l  #41,PiSCSIDebugMe(a5)
            jsr     AllocMem(a6)
            jsr     get_boardbase
            move.l  d0,PiSCSICopyFS(a5)

AlreadyLoaded:
            jsr     get_boardbase
            move.l  #480,PiSCSIDebugMe(a5)
            move.l  PiSCSIAddr2(a5),a0
            move.l  #1,PiSCSINextFS(a5)
            move.l  PiSCSIGetFS(a5),d0
            move.l  d0,d7
            cmp.l   #0,d0
            bne.w   FSNext

FSDone: 
            jsr     get_boardbase
            move.l  #37,PiSCSIDebugMe(a5)
            move.l  #32,PiSCSIDebugMe(a5) ; Couldn't open FileSystem.resource, Kick 1.2/1.3?

            movem.l (sp)+,d0-d7/a0-a6     ; Pop registers from stack
            bra.w   FSLoadExit

FileSysRes
            dc.l    0
            dc.l    0
            dc.b    NT_RESOURCE
            dc.b    0
            dc.l    FileSysName
            dc.l    FileSysCreator
.Head
            dc.l    .Tail
.Tail
            dc.l    0
            dc.l    .Head
            dc.b    NT_RESOURCE
            dc.b    0

****************************************************************
******
*  RomTag RTF_AFTERDOS: montar la unidad ADF0 cuando DOS ya esta en pie
****************************************************************
******
*  Va como DATO del boot ROM, con RTF_AFTERDOS (1<<2) y prioridad -100:
*  la clase que exec inicializa DESPUES de dos.library (esta en la
*  documentacion de InitCode, exec/initializers.asm). exec encuentra este
*  RomTag al escanear la ROM de la placa buscando RTC_MATCHWORD seguido
*  del backpointer que apunta a si mismo.
*
*  El init hace lo mismo que un "Mount ADF0:" escrito a mano: abrir
*  dos.library y llamar a DeviceProc("ADF0:"), que es quien arranca el
*  handler del sistema de ficheros del nodo que el boot ROM ya dejo en la
*  lista de DOS. DeviceProc() es la API que hay detras de Mount: no
*  inventa nada nuevo, hace exactamente eso.
*
*  Por que esta via y no la del nodo en el arranque: corre con DOS ya en
*  pie, que es la unica situacion donde esta probado en hardware que
*  funciona. No depende del encadenado de eb_MountList, ni del orden en
*  que dos.library procesa los nodos, ni de que el nodo lleve o no
*  seglist.
*
*  Senal de exito en el log del ARM: "FLP: open OK unit 0" (la traza del
*  driver), y el volumen ADF0: montado en el Amiga.
*
*  De momento solo la unidad 0, para verlo funcionar antes de poner las 8.

            cnop    0,4
AfterDosTag:
            dc.w    RTC_MATCHWORD
            dc.l    AfterDosTag             ; backpointer a si mismo
            dc.l    AfterDosTagEnd          ; donde sigue el escaneo
            dc.b    RTF_AFTERDOS
            dc.b    1                       ; version
            dc.b    NT_UNKNOWN              ; tipo
            dc.b    -100                    ; prioridad (convencion AFTERDOS)
            dc.l    AfterDosName
            dc.l    AfterDosId
            dc.l    AfterDosInit

AfterDosName:
            dc.b    13                      ; BSTR: longitud primero, no 0-terminada
            dc.b    'z3660_adfmount'
            cnop    0,2
AfterDosId:
            dc.b    25
            dc.b    'Z3660 ADF automount 1.0'
            cnop    0,2
AfterDosTagEnd:

AfterDosInit:
            movem.l d0-d2/a0-a1/a3/a6,-(sp)
            movea.l 4.w,a6                  ; exec.library
            lea     DosLibName(pc),a1
            moveq   #0,d0
            jsr     OpenLibrary(a6)
            tst.l   d0
            beq.s   .out
            move.l  d0,a3                   ; DOSBase
            lea     Adf0Name(pc),a1         ; "ADF0:"
            move.l  a3,a6
            jsr     DeviceProc(a6)          ; <- arranca el handler del nodo
            move.l  a3,a1
            movea.l 4.w,a6
            jsr     CloseLibrary(a6)
.out:
            movem.l (sp)+,d0-d2/a0-a1/a3/a6
            moveq   #0,d0
            rts

DosLibName: dc.b    'dos.library',0
Adf0Name:   dc.b    'ADF0:',0
            cnop    0,4
