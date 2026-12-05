// SPDX-License-Identifier: MIT
#ifndef _SCSI_H_
#define _SCSI_H_
#include <stdint.h>

#include "hunk-reloc.h"
//#include <ff.h>
#include "../defines.h"

//#define be16toh(val) __builtin_bswap16(val)
//#define htobe16(val) __builtin_bswap16(val)
//#define htobe32(val) __builtin_bswap32(val)
//#define be32toh(val) __builtin_bswap32(val)

#define MAX_NUM_MAPPED_ITEMS 8

#define TDF_EXTCOM (1<<15)

#define SCSI_CMD_INVALID 0
#define SCSI_CMD_RESET   1
#define SCSI_CMD_READ    2
#define SCSI_CMD_WRITE   3
#define SCSI_CMD_UPDATE  4
#define SCSI_CMD_CLEAR   5
#define SCSI_CMD_STOP    6
#define SCSI_CMD_START   7
#define SCSI_CMD_FLUSH   8
#define SCSI_CMD_NONSTD  9

#define TD_MOTOR        (SCSI_CMD_NONSTD+0)  // 9
#define TD_SEEK         (SCSI_CMD_NONSTD+1)  // 10
#define TD_FORMAT       (SCSI_CMD_NONSTD+2)  // 11
#define TD_REMOVE       (SCSI_CMD_NONSTD+3)  // 12
#define TD_CHANGENUM    (SCSI_CMD_NONSTD+4)  // 13
#define TD_CHANGESTATE  (SCSI_CMD_NONSTD+5)  // 15
#define TD_PROTSTATUS   (SCSI_CMD_NONSTD+6)  // 16
#define TD_RAWREAD      (SCSI_CMD_NONSTD+7)  // 17
#define TD_RAWWRITE     (SCSI_CMD_NONSTD+8)  // 18
#define TD_GETDRIVETYPE (SCSI_CMD_NONSTD+9)  // 19
#define TD_GETNUMTRACKS (SCSI_CMD_NONSTD+10) // 20
#define TD_ADDCHANGEINT (SCSI_CMD_NONSTD+11) // 21
#define TD_REMCHANGEINT (SCSI_CMD_NONSTD+12) // 22
#define TD_GETGEOMETRY  (SCSI_CMD_NONSTD+13) // 23
#define TD_EJECT        (SCSI_CMD_NONSTD+14) // 24
#define TD_LASTCOMM     (SCSI_CMD_NONSTD+15) // 25

#define ETD_WRITE    (SCSI_CMD_WRITE|TDF_EXTCOM)
#define ETD_READ     (SCSI_CMD_READ|TDF_EXTCOM)
#define ETD_MOTOR    (TD_MOTOR|TDF_EXTCOM)
#define ETD_SEEK     (TD_SEEK|TDF_EXTCOM)
#define ETD_FORMAT   (TD_FORMAT|TDF_EXTCOM)
#define ETD_UPDATE   (SCSI_CMD_UPDATE|TDF_EXTCOM)
#define ETD_CLEAR    (SCSI_CMD_CLEAR|TDF_EXTCOM)
#define ETD_RAWREAD  (TD_RAWREAD|TDF_EXTCOM)
#define ETD_RAWWRITE (TD_RAWWRITE|TDF_EXTCOM)

#define HD_SCSICMD 28

#define NSCMD_DEVICEQUERY 0x4000
#define NSCMD_TD_READ64   0xC000
#define NSCMD_TD_WRITE64  0xC001
#define NSCMD_TD_SEEK64   0xC002
#define NSCMD_TD_FORMAT64 0xC003

#define RDB_BLOCK_LIMIT 16

// RDSK
#define RDB_IDENTIFIER 0x5244534B
// PART
#define PART_IDENTIFIER 0x50415254
// FSHD
#define FS_IDENTIFIER 0x46534844

#define PISCSI_DRIVER_OFFSET 0x1000
/*
 * Offset of z3660_scsi.device inside z3660_scsi.rom (the shared autoconfig ROM:
 * bootrom + SCSI driver + floppy driver). Must match PISCSI_DRIVER_OFFSET in
 * scsi/makerom.c of z3660_dev_drivers, which lays the ROM out. Right after this
 * driver comes z3660_floppy.device at PIFLP_DRIVER_OFFSET (see floppy/floppy.h):
 * the driver is 8120 bytes, so 0x1000 + 8120 = 0x2FB8 < 0x3000, no overlap.
 */
#define NUM_FILESYSTEMS 32

#define PISCSI_MAX_FASTSEEK_ITEMS 1024

typedef struct piscsi_dev_ {
    uint32_t c;
    uint16_t h, s;
    uint64_t fs;
    uint64_t start_block;
    FIL *fd;
    uint32_t lba;
    uint32_t num_partitions;
    uint32_t fshd_offs;
    uint32_t block_size;
    uint8_t pdt;    // SCSI peripheral device type: 0x00 = direct-access disk, 0x05 = read-only CD-ROM
    struct PartitionBlock *pb[16];
    struct RigidDiskBlock *rdb;
    // Fast-seek link map table: [size][ncl,tcl]...[0], so N items cover
    // (N - 2) / 2 fragments.  256 items = 127 fragments.
    DWORD SeekTbl[PISCSI_MAX_FASTSEEK_ITEMS];
    uint32_t pb_addres[16];
} PISCSI_DEV;
typedef struct hunk_reloc_ {
    uint32_t src_hunk;
    uint32_t target_hunk;
    uint32_t offset;
} HUNK_RELOC;
typedef struct hunk_info_ {
    uint16_t current_hunk;
    uint16_t num_libs;
    uint8_t *libnames[256];
    uint32_t table_size, byte_size, alloc_size;
    uint32_t base_offset;
    uint32_t first_hunk, last_hunk, num_hunks, header_size;
    uint32_t reloc_hunks;
    uint32_t *hunk_offsets;
    uint32_t *hunk_sizes;
    /* How many entries hunk_offsets[]/hunk_sizes[] actually hold. num_hunks only describes what
     * the HUNK_HEADER claims, and a filesystem handler has no header at all, so the arrays are
     * grown on demand (see hunk_grow()). */
    uint32_t alloc_hunks;
    /* Where the BSS hunk lands and how big it is. The loader copies the driver
     * image verbatim, so the BSS region in memory ends up covered by whatever
     * bytes follow it in the file -- the BSS hunk's own symbol table. Nobody
     * zeroes it, and there is no crt0 here to do it, so a driver whose globals
     * assume zero (a static pointer checked against NULL, a counter) starts out
     * full of junk. Callers must memset this range after the copy. */
    uint32_t bss_offset;
    uint32_t bss_size;
} HUNK_INFO;
int process_hunk(uint32_t index, HUNK_INFO *info, FIL *f, HUNK_RELOC *r, int debug);
int load_lseg(PISCSI_DEV *d, uint8_t **buf_p, HUNK_INFO *i, HUNK_RELOC *relocs, uint32_t block_size);

void reloc_hunk(HUNK_RELOC *h, uint8_t *buf, HUNK_INFO *i, int debug);
void process_hunks(FIL *in, HUNK_INFO *h_info, HUNK_RELOC *r, uint32_t offset, int debug);
void reloc_hunks(HUNK_RELOC *r, uint8_t *buf, HUNK_INFO *h_info, int debug);

typedef struct piscsi_fs_ {
   struct FileSysHeaderBlock * fhb;
   uint32_t FS_ID;
   uint32_t handler;
   HUNK_RELOC relocs[4096];
   HUNK_INFO h_info;
   uint8_t *binary_data;
} PISCSI_FS;

//  .long 0 /* dos disk name */
//  .long 0 /* device file name */
//  .long 0 /* unit */
//  .long 0 /* flags */
struct DosEnvec {
    uint32_t de_TableSize;      /* Size of Environment vector */
    uint32_t de_SizeBlock;      /* in longwords: standard value is 128 */
    uint32_t de_SecOrg;         /* not used; must be 0 */
    uint32_t de_Surfaces;       /* # of heads (surfaces). drive specific */
    uint32_t de_SectorPerBlock; /* not used; must be 1 */
    uint32_t de_BlocksPerTrack; /* blocks per track. drive specific */
    uint32_t de_Reserved;       /* DOS reserved blocks at start of partition. */
    uint32_t de_PreAlloc;       /* DOS reserved blocks at end of partition */
    uint32_t de_Interleave;     /* usually 0 */
    uint32_t de_LowCyl;         /* starting cylinder. typically 0 */
    uint32_t de_HighCyl;        /* max cylinder. drive specific */
    uint32_t de_NumBuffers;     /* Initial # DOS of buffers.  */
    uint32_t de_BufMemType;     /* type of mem to allocate for buffers */
    uint32_t de_MaxTransfer;    /* Max number of bytes to transfer at a time */
    uint32_t de_Mask;           /* Address Mask to block out certain memory */
    int32_t  de_BootPri;        /* Boot priority for autoboot */
    uint32_t de_DosType;        /* ASCII (HEX) string showing filesystem type;
                                 * 0X444F5300 is old filesystem,
                                 * 0X444F5301 is fast file system */
    uint32_t de_Baud;           /* Baud rate for serial handler */
    uint32_t de_Control;        /* Control word for handler/filesystem */
    uint32_t de_BootBlocks;     /* Number of blocks containing boot code */

};

struct pihd_dosnode_data {
    uint32_t name_ptr;
    uint32_t dev_name_ptr;
    uint32_t unit;
    uint32_t flags;
    uint32_t node_len;
    uint32_t block_len;
    uint32_t pad1;
    uint32_t surf;
    uint32_t secs_per_block;
    uint32_t blocks_per_track;
    uint32_t reserved_blocks;
    uint32_t pad2;
    uint32_t interleave;
    uint32_t lowcyl;
    uint32_t highcyl;
    uint32_t buffers;
    uint32_t mem_type;
    uint32_t maxtransfer;
    uint32_t transfer_mask;
    uint32_t priority;
    uint32_t dostype;
};

struct RigidDiskBlock {
    uint32_t   rdb_ID;
    uint32_t   rdb_SummedLongs;
    int32_t    rdb_ChkSum;
    uint32_t   rdb_HostID;
    uint32_t   rdb_BlockBytes;
    uint32_t   rdb_Flags;
    /* block list heads */
    uint32_t   rdb_BadBlockList;
    uint32_t   rdb_PartitionList;
    uint32_t   rdb_FileSysHeaderList;
    uint32_t   rdb_DriveInit;
    uint32_t   rdb_Reserved1[6];
    /* physical drive characteristics */
    uint32_t   rdb_Cylinders;
    uint32_t   rdb_Sectors;
    uint32_t   rdb_Heads;
    uint32_t   rdb_Interleave;
    uint32_t   rdb_Park;
    uint32_t   rdb_Reserved2[3];
    uint32_t   rdb_WritePreComp;
    uint32_t   rdb_ReducedWrite;
    uint32_t   rdb_StepRate;
    uint32_t   rdb_Reserved3[5];
    /* logical drive characteristics */
    uint32_t   rdb_RDBBlocksLo;
    uint32_t   rdb_RDBBlocksHi;
    uint32_t   rdb_LoCylinder;
    uint32_t   rdb_HiCylinder;
    uint32_t   rdb_CylBlocks;
    uint32_t   rdb_AutoParkSeconds;
    uint32_t   rdb_HighRDSKBlock;
    uint32_t   rdb_Reserved4;
    /* drive identification */
    char    rdb_DiskVendor[8];
    char    rdb_DiskProduct[16];
    char    rdb_DiskRevision[4];
    char    rdb_ControllerVendor[8];
    char    rdb_ControllerProduct[16];
    char    rdb_ControllerRevision[4];
    char    rdb_DriveInitName[40];
};

struct DeviceNode {
    uint32_t    dn_Next;
    uint32_t    dn_Type;
    uint32_t    dn_Task;
    uint32_t    dn_Lock;
    uint8_t     *dn_Handler;
    uint32_t    dn_StackSize;
    int32_t     dn_Priority;
    uint32_t    dn_Startup;
    uint32_t    dn_SegList;
    uint32_t    dn_GlobalVec;
    uint8_t     *dn_Name;
};

struct PartitionBlock {
    uint32_t   pb_ID;
    uint32_t   pb_SummedLongs;
    int32_t    pb_ChkSum;
    uint32_t   pb_HostID;
    uint32_t   pb_Next;
    uint32_t   pb_Flags;
    uint32_t   pb_Reserved1[2];
    uint32_t   pb_DevFlags;
    uint8_t    pb_DriveName[32];
    uint32_t   pb_Reserved2[15];
    uint32_t   pb_Environment[20];
    uint32_t   pb_EReserved[12];
};

struct SCSICmd_ModeSense6 {
    uint8_t opcode;
    uint8_t reserved_dbd;
    uint8_t pc_pagecode;
    uint8_t subpage_code;
    uint8_t alloc_len;
    uint8_t control;
};

struct SCSICmd_RW10 {
    uint8_t opcode;
    uint8_t rdprotect_flags;
    uint32_t block;
    uint8_t res_groupnum;
    uint16_t len;
    uint8_t control;
};

struct FileSysHeaderBlock {
    uint32_t   fhb_ID;
    uint32_t   fhb_SummedLongs;
    int32_t    fhb_ChkSum;
    uint32_t   fhb_HostID;
    uint32_t   fhb_Next;
    uint32_t   fhb_Flags;
    uint32_t   fhb_Reserved1[2];
    uint32_t   fhb_DosType;
    uint32_t   fhb_Version;
    uint32_t   fhb_PatchFlags;
    uint32_t   fhb_Type;
    uint32_t   fhb_Task;
    uint32_t   fhb_Lock;
    uint32_t   fhb_Handler;
    uint32_t   fhb_StackSize;
    int32_t    fhb_Priority;
    int32_t    fhb_Startup;
    int32_t    fhb_SegListBlocks;
    int32_t    fhb_GlobalVec;
    uint32_t   fhb_Reserved2[23];
    uint8_t    fhb_FileSysName[84];
};

typedef enum {
  OP_TYPE_BYTE,
  OP_TYPE_WORD,
  OP_TYPE_LONGWORD,
  OP_TYPE_MEM,
  OP_TYPE_NUM,
} map_op_types;

int piscsi_init();
void piscsi_shutdown();
int piscsi_map_drive(char *filename, uint8_t index, uint64_t p0_Start, uint64_t p0_Len, uint8_t is_cd);
void piscsi_unmap_drive(uint8_t index);
PISCSI_DEV *piscsi_get_dev(uint8_t index);

void handle_piscsi_reg_write(uint32_t addr, uint32_t val, uint8_t type);
uint32_t handle_piscsi_read(uint32_t addr, uint8_t type);

/* Used by the floppy code too: the ADF boot nodes are given a file system from
 * this list, the same one the hard disk partitions get. */
extern PISCSI_FS filesystems[NUM_FILESYSTEMS];
extern uint8_t   piscsi_num_fs;

void piscsi_find_filesystems(PISCSI_DEV *d);
void piscsi_refresh_drives();

int load_fs(PISCSI_FS *fs, char *dosID);
#endif // _SCSI_H_
