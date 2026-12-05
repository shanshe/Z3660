// SPDX-License-Identifier: MIT
#ifndef Z3660_FLOPPY_ENUMS_H
#define Z3660_FLOPPY_ENUMS_H

/* SCSI enums commented out - see z3660_scsi_enums.h
#define NUM_SCSI_UNITS_MAX 18
#define PISCSI_OFFSET  0x00002000
#define PISCSI_REGSIZE 0x00010000
#define PISCSI_UPPER   0x80010000

#define SCSIERR_TIMEOUT  (1 << 7)
#define SCSIERR_PARAM    (1 << 6)
#define SCSIERR_ADDRESS  (1 << 5)
#define SCSIERR_ERASESEQ (1 << 4)
#define SCSIERR_CRC      (1 << 3)
#define SCSIERR_ILLEGAL  (1 << 2)
#define SCSIERR_ERASERES (1 << 1)
#define SCSIERR_IDLE     (1 << 0)

enum piscsi_stuff {
   PISCSI_BLOCK_SIZE = 512, // Deprecated, do not use
   PISCSI_MAX_BLOCK_SIZE = 65536,
   PISCSI_TRACK_SECTORS = 2048,
};
*/
enum floppy_cmds {
    PIFLP_CMD_READ         = 0x400,  // Read sector(s) from ADF
    PIFLP_CMD_WRITE        = 0x404,  // Write sector(s) to ADF
    PIFLP_CMD_DRVNUM       = 0x408,  // Select drive number (0-3)
    PIFLP_CMD_DRVTYPE      = 0x40C,  // Get drive type (0=none, 1=DD, 2=HD)
    PIFLP_CMD_TRACK        = 0x410,  // Set/get current track
    PIFLP_CMD_SIDE         = 0x414,  // Set/get current side (0 or 1)
    PIFLP_CMD_SECTOR       = 0x418,  // Set/get current sector
    PIFLP_CMD_MOTOR        = 0x41C,  // Motor on/off control
    PIFLP_CMD_SEEK         = 0x420,  // Seek to track
    PIFLP_CMD_STATUS       = 0x424,  // Get drive status
    PIFLP_CMD_CHANGE       = 0x428,  // Disk change status
    PIFLP_CMD_PROTECT      = 0x42C,  // Write protect status
    PIFLP_CMD_FORMAT       = 0x430,  // Format track
    PIFLP_CMD_READ_ADDR1   = 0x434,  // Read data address (offset)
    PIFLP_CMD_READ_ADDR2   = 0x438,  // Read data address (length)
    PIFLP_CMD_READ_ADDR3   = 0x43C,  // Read data address (buffer ptr)
    PIFLP_CMD_READ_ADDR4   = 0x440,  // Read data address (actual)
    PIFLP_CMD_WRITE_ADDR1  = 0x444,  // Write data address (offset)
    PIFLP_CMD_WRITE_ADDR2  = 0x448,  // Write data address (length)
    PIFLP_CMD_WRITE_ADDR3  = 0x44C,  // Write data address (buffer ptr)
    PIFLP_CMD_WRITE_ADDR4  = 0x450,  // Write data address (actual)
    PIFLP_CMD_DRVNUMX      = 0x454,  // Extended drive select (with side)
    PIFLP_CMD_READ64       = 0x458,  // 64-bit read command
    PIFLP_CMD_WRITE64      = 0x45C,  // 64-bit write command
    PIFLP_CMD_USED_DMA     = 0x460,  // DMA used flag
    PIFLP_CMD_BLOCKSIZE    = 0x464,  // Sector size (512 for DD, 1024 for HD)
    PIFLP_CMD_TOTALTRACKS  = 0x468,  // Total tracks (80 for DD, 80 for HD)
    PIFLP_CMD_TOTALSECTORS = 0x46C,  // Total sectors per track (11 DD, 22 HD)
    PIFLP_CMD_TOTALSIDES   = 0x470,  // Total sides (1 or 2)
    PIFLP_CMD_CYLINDERS    = 0x474,  // Number of cylinders
    PIFLP_CMD_HEADS        = 0x478,  // Number of heads
    PIFLP_CMD_SECPERTRACK  = 0x47C,  // Sectors per track
    PIFLP_CMD_DISKINSERTED = 0x480,  // Disk inserted flag (ADF loaded)
    PIFLP_CMD_ADFNAME      = 0x484,  // ADF filename pointer (ARM side)
    PIFLP_CMD_EJECT        = 0x488,
    PIFLP_CMD_DRIVER       = 0x48C,  // load Driver

    // Boot-ROM DosNode iteration (mirrors the SCSI PiSCSI{GetPart,GetPrio,
    // NextPart} + rom_partition[] machinery). The ARM builds one dos.library
    // MakeDosNode packet per floppy slot while handling PIFLP_CMD_DRIVER, and
    // the boot ROM walks them with these three registers: ask for the current
    // slot's packet, ask for its boot priority, then advance. The packets are
    // produced even when no ADF is mounted: the slot exists, the disk does not
    // (disk_inserted = 0), which is what lets the boot ROM create the units
    // without mounting anything.
    PIFLP_CMD_GETPART      = 0x490,  // pointer to current slot's DosNode packet (0 = no more)
    PIFLP_CMD_GETPRIO      = 0x494,  // boot priority of current slot
    PIFLP_CMD_NEXTPART     = 0x498,  // advance to the next slot
    PIFLP_CMD_SETFSH       = 0x49C,  // DeviceNode the boot ROM built for the current
                                     // slot; the ARM writes the file system handler in

    // Mount/eject on request, driven from the on-screen menu.
    //
    // The menu picks a unit and an ADF index from the config; the ARM does the
    // file work, because the Amiga side cannot reach the SD card. Nothing is
    // persisted and nothing is restarted: the image lives until power-off.
    //
    //   write PIFLP_CMD_MOUNT with (unit << 16) | adf_index
    //        -> ARM opens config.adf[adf_index] into that unit
    //   write PIFLP_CMD_UNMOUNT with the unit
    //        -> ARM closes it, the drive reports empty
    //
    // Reading PIFLP_CMD_MOUNT back returns 0 on success, non-zero on failure.
    PIFLP_CMD_MOUNT        = 0x4E0,  // (unit << 16) | adf index -> mount that ADF
    PIFLP_CMD_UNMOUNT      = 0x4E4,  // unit -> eject
    PIFLP_CMD_MOUNT_RESULT = 0x4E8,  // last mount result (0 = ok)

    // Global change counter: bumped on EVERY mount/eject, whichever unit.
    //
    // PIFLP_CMD_CHANGE is per unit and needs the unit selected first, so
    // reading it means writing PIFLP_CMD_DRVNUM -- and that register is shared
    // state. That is fine from begin_io (one command at a time) but not from a
    // polling task, which would race the driver mid-transfer. This one has no
    // state at all: read it, and if it moved, something happened; only then is
    // it worth selecting each unit and looking closer.
    PIFLP_CMD_CHANGE_GLOBAL = 0x4EC,

    // Per-unit block size registers (like SCSI)
    PIFLP_CMD_BLOCKSIZE0   = 0x4A0,
    PIFLP_CMD_BLOCKSIZE1   = 0x4A4,
    PIFLP_CMD_BLOCKSIZE2   = 0x4A8,
    PIFLP_CMD_BLOCKSIZE3   = 0x4AC,
    PIFLP_CMD_BLOCKSIZE4   = 0x4B0,
    PIFLP_CMD_BLOCKSIZE5   = 0x4B4,
    PIFLP_CMD_BLOCKSIZE6   = 0x4B8,
    PIFLP_CMD_BLOCKSIZE7   = 0x4BC,

    // Per-unit total blocks registers
    PIFLP_CMD_BLOCKS0      = 0x4C0,
    PIFLP_CMD_BLOCKS1      = 0x4C4,
    PIFLP_CMD_BLOCKS2      = 0x4C8,
    PIFLP_CMD_BLOCKS3      = 0x4CC,
    PIFLP_CMD_BLOCKS4      = 0x4D0,
    PIFLP_CMD_BLOCKS5      = 0x4D4,
    PIFLP_CMD_BLOCKS6      = 0x4D8,
    PIFLP_CMD_BLOCKS7      = 0x4DC,

    // Debug registers
    PIFLP_DBG_MSG          = 0x500,
    PIFLP_DBG_VAL1         = 0x510,
    PIFLP_DBG_VAL2         = 0x514,
    PIFLP_DBG_VAL3         = 0x518,
    PIFLP_DBG_VAL4         = 0x51C,
    PIFLP_DBG_VAL5         = 0x520,
};

// Debug message IDs
enum floppy_dbg_msgs {
    DBG_FLP_INIT,
    DBG_FLP_OPENDEV,
    DBG_FLP_CLOSEDEV,
    DBG_FLP_CHS,
    DBG_FLP_IOCMD,
    DBG_FLP_CLEANUP,
    DBG_FLP_BEGINIO,
    DBG_FLP_ABORTIO,
    DBG_FLP_READ,
    DBG_FLP_WRITE,
    DBG_FLP_SEEK,
    DBG_FLP_MOTOR,
    DBG_FLP_FORMAT,
    DBG_FLP_ERR,
    DBG_FLP_UNHANDLED,
};
/*
enum scsi_commands {
   SCSICMD_TEST_UNIT_READY = 0x00,
   SCSICMD_REWIND = 0x01,
   SCSICMD_REQUEST_SENSE = 0x03,
   SCSICMD_FORMAT = 0x04,
   SCSICMD_READ_BLOCK_LIMITS = 0x05,
   SCSICMD_REASSIGN_BLOCKS = 0x07,
   SCSICMD_INITIALIZE_ELEMENT_STATUS = 0x07,
   SCSICMD_READ_6 = 0x08,
   SCSICMD_WRITE_6 = 0x0A,
   SCSICMD_SEEK_6 = 0x0B,
   SCSICMD_READ_REVERSE_6 = 0x0F,
   SCSICMD_WRITE_FILEMARKS_6 = 0x10,
   SCSICMD_SPACE_6 = 0x11,
   SCSICMD_INQUIRY = 0x12,
   SCSICMD_VERIFY_6 = 0x13,
   SCSICMD_RECOVER_BUFFERED_DATA = 0x14,
   SCSICMD_MODE_SELECT_6 = 0x15,
   SCSICMD_RESERVE_6 = 0x16,
   SCSICMD_RELEASE_6 = 0x17,
   SCSICMD_COPY = 0x18,
   SCSICMD_ERASE_6 = 0x19,
   SCSICMD_MODE_SENSE_6 = 0x1A,
   SCSICMD_START_STOP_UNIT = 0x1B,
   SCSICMD_LOAD_UNLOAD = 0x1B,
   SCSICMD_RECEIVE_DIAGNOSTIC_RESULTS = 0x1C,
   SCSICMD_SEND_DIAGNOSTIC = 0x1D,
   SCSICMD_PREVENT_ALLOW_MEDIUM_REMOVAL = 0x1E,
   SCSICMD_READ_FORMAT_CAPACITIES = 0x23,
   SCSICMD_READ_CAPACITY_10 = 0x25,
   SCSICMD_READ_10 = 0x28,
   SCSICMD_READ_GENERATION = 0x29,
   SCSICMD_WRITE_10 = 0x2A,
   SCSICMD_SEEK_10 = 0x2B,
   SCSICMD_LOCATE_10 = 0x2B,
   SCSICMD_ERASE_10 = 0x2C,
   SCSICMD_READ_UPDATED_BLOCK = 0x2D,
   SCSICMD_WRITE_AND_VERIFY_10 = 0x2E,
   SCSICMD_VERIFY_10 = 0x2F,
   SCSICMD_SET_LIMITS_10 = 0x33,
   SCSICMD_PREFETCH_10 = 0x34,
   SCSICMD_READ_POSITION = 0x34,
   SCSICMD_SYNCHRONIZE_CACHE_10 = 0x35,
   SCSICMD_LOCK_UNLOCK_CACHE_10 = 0x36,
   SCSICMD_READ_DEFECT_DATA_10 = 0x37,
   SCSICMD_INITIALIZE_ELEMENT_STATUS_WITH_RANGE = 0x37,
   SCSICMD_MEDIUM_SCAN = 0x38,
   SCSICMD_COMPARE = 0x39,
   SCSICMD_COPY_AND_VERIFY = 0x3A,
   SCSICMD_WRITE_BUFFER = 0x3B,
   SCSICMD_READ_BUFFER = 0x3C,
   SCSICMD_UPDATE_BLOCK = 0x3D,
   SCSICMD_READ_LONG_10 = 0x3E,
   SCSICMD_WRITE_LONG_10 = 0x3F,
   SCSICMD_CHANGE_DEFINITION = 0x40,
   SCSICMD_WRITE_SAME_10 = 0x41,
   SCSICMD_UNMAP = 0x42,
   SCSICMD_READ_TOC_PMA_ATIP = 0x43,
   SCSICMD_REPORT_DENSITY_SUPPORT = 0x44,
   SCSICMD_PLAY_AUDIO_10 = 0x45,
   SCSICMD_GET_CONFIGURATION = 0x46,
   SCSICMD_PLAY_AUDIO_MSF = 0x47,
   SCSICMD_SANITIZE = 0x48,
   SCSICMD_GET_EVENT_STATUS_NOTIFICATION = 0x4A,
   SCSICMD_PAUSE_RESUME = 0x4B,
   SCSICMD_LOG_SELECT = 0x4C,
   SCSICMD_LOG_SENSE = 0x4D,
   SCSICMD_XDWRITE_10 = 0x50,
   SCSICMD_XPWRITE_10 = 0x51,
   SCSICMD_READ_DISC_INFORMATION = 0x51,
   SCSICMD_XDREAD_10 = 0x52,
   SCSICMD_XDWRITEREAD_10 = 0x53,
   SCSICMD_SEND_OPC_INFORMATION = 0x54,
   SCSICMD_MODE_SELECT_10 = 0x55,
   SCSICMD_RESERVE_10 = 0x56,
   SCSICMD_RELEASE_10 = 0x57,
   SCSICMD_REPAIR_TRACK = 0x58,
   SCSICMD_MODE_SENSE_10 = 0x5A,
   SCSICMD_CLOSE_TRACK_SESSION = 0x5B,
   SCSICMD_READ_BUFFER_CAPACITY = 0x5C,
   SCSICMD_SEND_CUE_SHEET = 0x5D,
   SCSICMD_PERSISTENT_RESERVE_IN = 0x5E,
   SCSICMD_PERSISTENT_RESERVE_OUT = 0x5F,
   SCSICMD_EXTENDED_CDB = 0x7E,
   SCSICMD_VARIABLELENGTH_CDB = 0x7F,
   SCSICMD_XDWRITE_EXTENDED_16 = 0x80,
   SCSICMD_WRITE_FILEMARKS_16 = 0x80,
   SCSICMD_READ_REVERSE_16 = 0x81,
   SCSICMD_3RDPARTY_COPY_OUT_CMDS = 0x83,
   SCSICMD_3RDPARTY_COPY_IN_CMDS = 0x84,
   SCSICMD_ATA_PASSTHROUGH_16 = 0x85,
   SCSICMD_ACCESS_CONTROL_IN = 0x86,
   SCSICMD_ACCESS_CONTROL_OUT = 0x87,
   SCSICMD_READ_16 = 0x88,
   SCSICMD_COMPARE_AND_WRITE = 0x89,
   SCSICMD_WRITE_16 = 0x8A,
   SCSICMD_ORWRITE = 0x8B,
   SCSICMD_READ_ATTRIBUTE = 0x8C,
   SCSICMD_WRITE_ATTRIBUTE = 0x8D,
   SCSICMD_WRITE_AND_VERIFY_16 = 0x8E,
   SCSICMD_VERIFY_16 = 0x8F,
   SCSICMD_PREFETCH_16 = 0x90,
   SCSICMD_SYNCHRONIZE_CACHE_16 = 0x91,
   SCSICMD_SPACE_16 = 0x91,
   SCSICMD_LOCK_UNLOCK_CACHE_16 = 0x92,
   SCSICMD_LOCATE_16 = 0x92,
   SCSICMD_WRITE_SAME_16 = 0x93,
   SCSICMD_ERASE_16 = 0x93,
   SCSICMD_SERVICE_ACTION_BIDIRECTIONAL = 0x9D,
   SCSICMD_SERVICE_ACTION_IN_16 = 0x9E,
   SCSICMD_SERVICE_ACTION_OUT_16 = 0x9F,
   SCSICMD_REPORT_LUNS = 0xA0,
   SCSICMD_ATA_PASSTHROUGH_12 = 0xA1,
   SCSICMD_SECURITY_PROTOCOL_IN = 0xA2,
   SCSICMD_MAINTENANCE_IN = 0xA3,
   SCSICMD_MAINTENANCE_OUT = 0xA4,
   SCSICMD_REPORT_KEY = 0xA4,
   SCSICMD_MOVE_MEDIUM = 0xA5,
   SCSICMD_PLAY_AUDIO_12 = 0xA5,
   SCSICMD_EXCHANGE_MEDIUM = 0xA6,
   SCSICMD_MOVE_MEDIUM_ATTACHED = 0xA7,
   SCSICMD_READ_12 = 0xA8,
   SCSICMD_SERVICE_ACTION_OUT_12 = 0xA9,
   SCSICMD_WRITE_12 = 0xAA,
   SCSICMD_SERVICE_ACTION_IN_12 = 0xAB,
   SCSICMD_ERASE_12 = 0xAC,
   SCSICMD_READ_DVD_STRUCTURE = 0xAD,
   SCSICMD_WRITE_AND_VERIFY_12 = 0xAE,
   SCSICMD_VERIFY_12 = 0xAF,
   SCSICMD_SEARCH_DATA_HIGH_12 = 0xB0,
   SCSICMD_SEARCH_DATA_EQUAL_12 = 0xB1,
   SCSICMD_SEARCH_DATA_LOW_12 = 0xB2,
   SCSICMD_SET_LIMITS_12 = 0xB3,
   SCSICMD_READ_ELEMENT_STATUS_ATTACHED = 0xB4,
   SCSICMD_SECURITY_PROTOCOL_OUT = 0xB5,
   SCSICMD_SEND_VOLUME_TAG = 0xB6,
   SCSICMD_READ_DEFECT_DATA_12 = 0xB7,
   SCSICMD_READ_ELEMENT_STATUS = 0xB8,
   SCSICMD_READ_CD_MSF = 0xB9,
   SCSICMD_REDUNDANCY_GROUP_IN = 0xBA,
   SCSICMD_REDUNDANCY_GROUP_OUT = 0xBB,
   SCSICMD_SPARE_IN = 0xBC,
   SCSICMD_SPARE_OUT = 0xBD,
   SCSICMD_VOLUME_SET_IN = 0xBE,
   SCSICMD_VOLUME_SET_OUT = 0xBF,
};

#define TD_READ64           24
#define TD_WRITE64          25
#define TD_SEEK64           26
#define TD_FORMAT64         27

#define NSCMD_TD_READ64     0xC000
#define NSCMD_TD_WRITE64    0xC001
#define NSCMD_TD_SEEK64     0xC002
#define NSCMD_TD_FORMAT64   0xC003
*/
#endif // Z3660_FLOPPY_ENUMS_H
