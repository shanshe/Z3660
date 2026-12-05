// SPDX-License-Identifier: MIT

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
#include <xil_cache.h>

#include "z3660_scsi_enums.h"
#include "scsi.h"

#include "rdb_scan.h"
/* rdb_scan.h is standalone so the host test can include it; keep its constants
 * pinned to the ones the rest of this file uses. */
_Static_assert(RDB_SCAN_CHUNK == PISCSI_MAX_BLOCK_SIZE, "rdb_scan chunk != PISCSI_MAX_BLOCK_SIZE");
_Static_assert(RDB_SCAN_LIMIT == RDB_BLOCK_LIMIT, "rdb_scan limit != RDB_BLOCK_LIMIT");
_Static_assert(RDB_SCAN_IDENTIFIER == RDB_IDENTIFIER, "rdb_scan id != RDB_IDENTIFIER");
#include "../config_file.h"
#include "../debug_console.h"
#include "../cpu_emulator.h"

extern CONFIG config;
#define BE(val) be32toh(val)
#define BE16(val) be16toh(val)

// Uncomment the line below to enable debug output
//#define PISCSI_DEBUG
uint32_t used_dma=0;
uint32_t piscsi_error=0;
uint32_t piscsi_seq=0;
uint32_t piscsi_driver_loads=0;
#define MEMCPY memcpy
//#define MEMCPY memcpy_neon
//extern void *(memcpy_neon)(void * dst, const void * src, u32 n);

#ifdef PISCSI_DEBUG
#define read8(a) *(uint8_t*)(a)
#define DEBUG printf
//#define DEBUG_TRIVIAL printf
#define DEBUG_TRIVIAL(...)

static const char *op_type_names[4] = {
      "BYTE",
      "WORD",
      "LONGWORD",
      "MEM",
};
#else
#define DEBUG_TRIVIAL(...)
//#define NO_DEBUG_CONSOLE
#ifdef NO_DEBUG_CONSOLE
#define DEBUG(...)
#else
extern DEBUG_CONSOLE debug_console;
void DEBUG(const char *format, ...)
{
   if(debug_console.debug_scsi==0)   // SCSI debug channel (DSCSI menu toggle)
      return;
   va_list args;
   va_start(args, format);
   vprintf(format,args);
   va_end(args);
}
static const char *op_type_names[4] = {
      "BYTE",
      "WORD",
      "LONGWORD",
      "MEM",
};
#endif
#endif

#ifdef FAKESTORM
#define lseek64 lseek
#endif

struct emulator_config *cfg;

PISCSI_DEV devs[NUM_SCSI_UNITS_MAX];
PISCSI_FS filesystems[NUM_FILESYSTEMS];

uint8_t piscsi_num_fs = 0;

uint8_t piscsi_cur_drive = 0;
uint32_t piscsi_u32_read[4];
uint32_t piscsi_u32_write[4];
uint32_t piscsi_dbg[8];
uint32_t piscsi_rom_size = 0;
uint8_t *piscsi_rom_ptr=NULL;

/* Reference checksum of the SCSI boot ROM as loaded, and a verifier. The image lives in three
 * places (BOOT_ROM_ADDRESS = rtg_base+0x6000, the 0x10006000 copy and the 0x00E96000 copy the
 * guest reads at autoconfig) and nothing upstream is allowed to write it, so any difference
 * means somebody stepped on it - a stray pointer, a guest write that used to be mirrored into
 * the RTG window, or a stale cache. Verified every time a driver or file system is handed to
 * the guest, and silent when everything is intact. */
uint32_t piscsi_rom_csum = 0;
#define PISCSI_ROM_COPY2 0x10006000UL
#define PISCSI_ROM_COPY3 0x00E96000UL

static uint32_t piscsi_rom_sum (const uint8_t *p, uint32_t n)
{
   /* FNV-1a. An additive or shl-based sum is no good here: shifting left forgets every byte
    * older than 32 positions, and this image is 16 KB of code followed by 112 KB of zeros, so
    * the whole region hashed to 0 and the verification could not detect anything. */
   uint32_t s = 2166136261u;
   for (uint32_t i = 0; i < n; i++)
      s = (s ^ p[i]) * 16777619u;
   return s;
}

static void piscsi_rom_verify (const char *when)
{
   const uint8_t *src = (const uint8_t *)BOOT_ROM_ADDRESS;
   const uint8_t *cp2 = (const uint8_t *)PISCSI_ROM_COPY2;
   const uint8_t *cp3 = (const uint8_t *)PISCSI_ROM_COPY3;
   uint32_t now = piscsi_rom_sum (src, BOOT_ROM_SIZE);
   int32_t diff2 = -1, diff3 = -1;

   /* Two different questions: is the source still the image that was loaded, and are the two
    * copies still equal to the source? The second one gives the offending offset. */
   for (uint32_t i = 0; i < BOOT_ROM_SIZE; i++) {
      if (diff2 < 0 && cp2[i] != src[i]) diff2 = (int32_t)i;
      if (diff3 < 0 && cp3[i] != src[i]) diff3 = (int32_t)i;
      if (diff2 >= 0 && diff3 >= 0) break;
   }
   if (now != piscsi_rom_csum)
      printf ("[PISCSI] Boot ROM SOURCE CHANGED at %s: %08lX, expected %08lX\n",
              when, (unsigned long)now, (unsigned long)piscsi_rom_csum);
   if (diff2 >= 0 || diff3 >= 0)
   {
      printf ("[PISCSI] Boot ROM COPY DIFFERS at %s: 10006000 ", when);
      if (diff2 < 0) printf ("same"); else printf ("+%05lX", (unsigned long)diff2);
      printf (", 00E96000 ");
      if (diff3 < 0) printf ("same"); else printf ("+%05lX", (unsigned long)diff3);
      printf ("\n");
   }
}

uint32_t rom_partitions[128];
uint32_t rom_partition_prio[128];
uint32_t rom_partition_dostype[128];
uint32_t rom_cur_partition = 0, rom_cur_fs = 0;

extern uint8_t ac_piscsi_rom[];

char partition_names[128][32];
unsigned int times_used[128];
unsigned int num_partition_names = 0;

HUNK_INFO piscsi_hinfo;
HUNK_RELOC piscsi_hreloc[2048];
static FATFS fatfs;

int piscsi_init() {
   memset(filesystems, 0x00, sizeof(filesystems));
   if(config.scsiboot==0)
   {
      ACTIVITY_LED_OFF; // OFF
      return(0);
   }
   ACTIVITY_LED_ON; // ON

   for (int i = 0; i < NUM_SCSI_UNITS_MAX; i++) {
      devs[i].fd = 0;
      devs[i].lba = 0;
      devs[i].c = devs[i].h = devs[i].s = 0;
      devs[i].SeekTbl[0]=0;
   }
   for (int i = 0; i < 128; i++) {
      memset(partition_names[i], 0x00, 32);
      times_used[i] = 0;
   }
   num_partition_names = 0;
   TCHAR *Path = DEFAULT_ROOT;
   f_clk_mount(&fatfs, Path, 1); // 1 mount immediately
   // force to load piscsi always
   piscsi_rom_ptr = NULL;
   if (piscsi_rom_ptr == NULL) {
      FIL in;
      int ret = f_open(&in,DEFAULT_ROOT "z3660_scsi.rom", FA_READ | FA_OPEN_EXISTING);
      if (ret != FR_OK) {
         printf("[PISCSI] Could not open PISCSI Boot ROM file for reading!\n");
         // Zero out the boot ROM offset from the autoconfig ROM.
         //            ac_piscsi_rom[20] = 0;
         //            ac_piscsi_rom[21] = 0;
         //            ac_piscsi_rom[22] = 0;
         //            ac_piscsi_rom[23] = 0;
         ACTIVITY_LED_OFF; // OFF
         return(0); // Boot ROM disabled
      }
      piscsi_rom_size = f_size(&in);
      f_lseek(&in, 0);
      piscsi_rom_ptr =(uint8_t*)BOOT_ROM_ADDRESS;
      unsigned int n_bytes;
      memset((uint8_t*) piscsi_rom_ptr,0,BOOT_ROM_SIZE);
      f_read(&in,piscsi_rom_ptr, piscsi_rom_size, &n_bytes);
      uint32_t* ptr_src=(uint32_t*)BOOT_ROM_ADDRESS;
      printf("rtg_base %" PRIxPTR "\n",rtg_base);
      uint32_t* ptr_dst1=(uint32_t*)0x10006000;
      uint32_t* ptr_dst2=(uint32_t*)0x00E96000;
      for(int i=0;i<BOOT_ROM_SIZE/4;i++)
      {
         ptr_dst1[i]=ptr_src[i];
         ptr_dst2[i]=ptr_src[i];
      }
      f_lseek(&in, PISCSI_DRIVER_OFFSET);
      process_hunks(&in, &piscsi_hinfo, piscsi_hreloc, PISCSI_DRIVER_OFFSET,0);
      f_close(&in);

      /* The image was just memset + f_read + copied to two more places, i.e. written through
       * this core's caches. Whoever reads it next (Core 1 serving the guest, or the FPGA on a
       * DMA) does so through another path, so the lines have to reach DDR: flush (write back)
       * and then invalidate (drop the copies). Without this the guest can be served a mixture
       * of the new image and the previous one. */
      Xil_DCacheFlush();
      Xil_DCacheInvalidate();

      piscsi_rom_csum = piscsi_rom_sum ((const uint8_t *)BOOT_ROM_ADDRESS, BOOT_ROM_SIZE);
      printf("[PISCSI] Boot ROM %08lX B, checksum %08lX\n",
             (unsigned long)piscsi_rom_size, (unsigned long)piscsi_rom_csum);
      printf("[PISCSI] Loaded SCSI Boot ROM.\n");
   } else {
      printf("[PISCSI] Boot ROM already loaded.\n");
   }
   //    fflush(stdout);
   // first the hdfs
   for(int i=0;i<7;i++)
   {
      if(config.scsi_num[i]>=0 && config.scsi_num[i]<=19)
         if(config.hdf[config.scsi_num[i]][0]!=0)
            piscsi_map_drive(config.hdf[config.scsi_num[i]], i, 0, 0, config.is_iso[config.scsi_num[i]]);
   }
   uint32_t root_partition_length=-1L;
   // and now the SD partitions
   DEBUG("[PISCSI] Init mount_sd_0x76=%d\n",config.mount_sd_0x76);
   uint8_t buff[512];
   DRESULT ret = disk_read(0,buff,0,1);
   if(ret==0)
   {
      for(int i=0;i<4;i++)
      {
         uint8_t *b = &buff[0x1be + 16 *  i];
         uint8_t p0_Type = b[4];
         uint32_t p0_Start = b[8] | (b[9] << 8) | (b[10] << 16) | (b[11] << 24);
         uint32_t p0_Len = b[12] | (b[13] << 8) | (b[14] << 16) | (b[15] << 24);
         if(p0_Type != 0) {
            if(i==0 && p0_Type != 0x76) root_partition_length=p0_Start-0x800;
            printf("Partition %d: type 0x%02X, start 0x%08lX, length 0x%08lx\n",i,p0_Type, p0_Start, p0_Len);
            if(p0_Type == 0x76
               || p0_Type == 0x0E // FAT16
               || p0_Type == 0x07 // exFAT
               || p0_Type == 0x0C // FAT32 CHS
               || p0_Type == 0x0B // FAT32 LBA
               )
            {
               if(config.mount_sd_0x76)
               {
                  piscsi_map_drive("",11+i,p0_Start,p0_Len,0); // 10 reserved for the full SD
               }
            }
         }
      }
   }
   // and finally, the full SD
   DEBUG("[PISCSI] Init mount_sd_root=%d\n",config.mount_sd_root);
   if(config.mount_sd_root)
   {
      if(root_partition_length!=(uint32_t)-1L)
      {
         printf("Full SD start 0, length 0x%08lx\n", root_partition_length);
         piscsi_map_drive("",10,0,root_partition_length,0);
      }
   }
   Xil_L1DCacheFlush();
   Xil_L2CacheFlush();

   ACTIVITY_LED_OFF; // OFF
   return(1); // Boot ROM loaded
}

void piscsi_shutdown() {
   if(config.scsiboot==0)
   {
      ACTIVITY_LED_OFF; // OFF
      return;
   }
   Xil_ExceptionDisable();

   printf("[PISCSI] Shutting down PiSCSI...");
   // first the hdfs
   for (int i = 0; i < 8; i++) {
      if (devs[i].fd != 0) {
         //            FRESULT res=
         f_close(devs[i].fd);
         //printf("\nresult %d %d",i,res);
         devs[i].fd = 0;
         devs[i].block_size = 0;
      }
   }
   // and now the SD partitions
   for (int i = 10; i < NUM_SCSI_UNITS_MAX; i++) {
      if (devs[i].fd != 0) {
         devs[i].fd = 0;
         devs[i].block_size = 0;
      }
   }

   for (int i = 0; i < NUM_FILESYSTEMS; i++) {
      if (filesystems[i].binary_data) {
         free(filesystems[i].binary_data);
         filesystems[i].binary_data = NULL;
      }
      if (filesystems[i].fhb) {
         free(filesystems[i].fhb);
         filesystems[i].fhb = NULL;
      }
      filesystems[i].h_info.current_hunk = 0;
      filesystems[i].h_info.reloc_hunks = 0;
      filesystems[i].FS_ID = 0;
      filesystems[i].handler = 0;
   }
//   f_umount(DEFAULT_ROOT);
   printf("...Done\n");
   Xil_ExceptionEnable();
}

void piscsi_find_partitions(PISCSI_DEV *d) {
   ACTIVITY_LED_ON; // ON
   FIL *fd = d->fd;
   int cur_partition = 0;
   uint8_t tmp;

   if (!d->rdb || d->rdb->rdb_PartitionList == 0) {
      DEBUG("[PISCSI] No partitions on disk.\n");
      ACTIVITY_LED_OFF; // OFF
      return;
   }

   unsigned char *block = malloc(d->block_size);
   DEBUG("Malloc block=0x%08lX\n",(uint32_t)block);
   uint64_t next = ((uint64_t)BE(d->rdb->rdb_PartitionList));
   if(fd>(FIL *)1)
      f_lseek(fd, next * d->block_size);
   next_partition:;
   if(fd>(FIL *)1)
   {
      unsigned int n_bytes;
      f_read(fd, block, d->block_size,&n_bytes);
   }
   else
   {
      //DRESULT res =
      disk_read(0,block,next + d->start_block,1);
   }
   Xil_L1DCacheFlush();

   uint32_t first = be32toh(*((uint32_t *)&block[0]));
   if (first != PART_IDENTIFIER) {
      DEBUG("Entry at block %ld is not a valid partition. Aborting.\n", BE(d->rdb->rdb_PartitionList));
      DEBUG("Freeing block=0x%08lX\n",(uint32_t)block);
      free(block);
      ACTIVITY_LED_OFF; // OFF
      return;
   }

   struct PartitionBlock *pb = (struct PartitionBlock *)block;
   tmp = pb->pb_DriveName[0];
   pb->pb_DriveName[tmp + 1] = 0x00;
   printf("[PISCSI] Partition %d: %s (%d)\n", cur_partition, pb->pb_DriveName + 1, pb->pb_DriveName[0]);
   DEBUG("Checksum: %.8lX HostID: %ld\n", BE(pb->pb_ChkSum), BE(pb->pb_HostID));
   DEBUG("Flags: %ld (%.8lX) Devflags: %ld (%.8lX)\n", BE(pb->pb_Flags), BE(pb->pb_Flags), BE(pb->pb_DevFlags), BE(pb->pb_DevFlags));
   d->pb[cur_partition] = pb;

   for (int i = 0; i < 128; i++) {
      if (strcmp((char *)pb->pb_DriveName + 1, partition_names[i]) == 0) {
         DEBUG("[PISCSI] Duplicate partition name %s. Temporarily renaming to %s_%d.\n", pb->pb_DriveName + 1, pb->pb_DriveName + 1, times_used[i] + 1);
         times_used[i]++;
         sprintf((char *)pb->pb_DriveName + 1 + pb->pb_DriveName[0], "_%d", times_used[i]);
         pb->pb_DriveName[0] += 2;
         if (times_used[i] > 9)
            pb->pb_DriveName[0]++;
         goto partition_renamed;
      }
   }
   sprintf(partition_names[num_partition_names], "%s", pb->pb_DriveName + 1);
   num_partition_names++;

   partition_renamed:

   if (d->pb[cur_partition]->pb_Next != 0xFFFFFFFF) {
      next = be32toh(pb->pb_Next);
      block = malloc(d->block_size);
      DEBUG("Malloc block=0x%08lX\n",(uint32_t)block);
//        lseek64(fd, next * d->block_size, SEEK_SET);
      if(fd>(FIL *)1)
         f_lseek(fd, next * d->block_size);
      cur_partition++;
      DEBUG("[PISCSI] Next partition at block %ld.\n", be32toh(pb->pb_Next));
      goto next_partition;
   }
   DEBUG("[PISCSI] No more partitions on disk.\n");
   d->num_partitions = cur_partition + 1;
   //    d->fshd_offs = lseek64(fd, 0, SEEK_CUR);
   if(fd>(FIL *)1)
      d->fshd_offs = fd->fptr;
   else
      d->fshd_offs = next*d->block_size;
   ACTIVITY_LED_OFF; // OFF
   return;
}
int isPrintableChar(char c)
{
   if(c>=' ' && c<='~') return 1; // printable chars
   return(0);
}
/* The two FatFS seams rdb_scan() reads a disk image through.  Cache maintenance is a
 * transport concern and lives here, not in the policy. */
static int rdb_fatfs_read_sector(void *ctx, uint32_t sector, uint8_t *buf)
{
   FIL *fd = (FIL *)ctx;
   unsigned int n_bytes;
   f_lseek(fd, (FSIZE_t)sector * RDB_SCAN_SECTOR);
   if(f_read(fd, buf, RDB_SCAN_SECTOR, &n_bytes)!=FR_OK)
      return 0;
   Xil_L1DCacheFlush();
   return n_bytes==RDB_SCAN_SECTOR;
}
static uint32_t rdb_fatfs_read_chunk(void *ctx, uint32_t index, uint8_t *buf)
{
   FIL *fd = (FIL *)ctx;
   unsigned int n_bytes;
   f_lseek(fd, (FSIZE_t)index * RDB_SCAN_CHUNK);
   if(f_read(fd, buf, RDB_SCAN_CHUNK, &n_bytes)!=FR_OK)
      return 0;
   Xil_L1DCacheFlush();
   return n_bytes;
}
int piscsi_parse_rdb(PISCSI_DEV *d) {
   ACTIVITY_LED_ON; // ON
   FIL *fd = d->fd;
   int i = 0;
   uint8_t *block = malloc(PISCSI_MAX_BLOCK_SIZE);

   if(fd>(FIL *)1)
   {
      /* Image-file path: the scan policy lives in rdb_scan.h (blocks 0..15, see there). */
      rdb_reader reader = { rdb_fatfs_read_sector, rdb_fatfs_read_chunk, fd };
      rdb_scan_result found = rdb_scan(&reader, block, &i);
      if(found==RDB_SCAN_NONE)
         goto no_rdb_found;
      if(found==RDB_SCAN_SUB_LBA0)
         printf("[PISCSI] RDB at sector %d (sector 0 empty).\n", i);
      goto rdb_found;
   }
   /* Raw SD path: unchanged.  It already reads one 512-byte block per index, so it has
    * always scanned blocks 0..15. */
   for (i = 0; i < RDB_BLOCK_LIMIT; i++) {
      //DRESULT res =
//      disk_read(0,block,i * 512 + d->start_block,PISCSI_MAX_BLOCK_SIZE/512);
      disk_read(0,block,i + d->start_block,1);

      printf("disk_read block %08lX i=%d %02X%02X%02X%02X ",(uint32_t)(i * 512 + d->start_block),i,block[0],block[1],block[2],block[3]);
      printf("%c",isPrintableChar(block[0])?block[0]:'.');
      printf("%c",isPrintableChar(block[1])?block[1]:'.');
      printf("%c",isPrintableChar(block[2])?block[2]:'.');
      printf("%c\n",isPrintableChar(block[3])?block[3]:'.');

      Xil_L1DCacheFlush();
      if (rdb_magic_here(block))
         goto rdb_found;
   }
   goto no_rdb_found;
   rdb_found:;
   struct RigidDiskBlock *rdb = (struct RigidDiskBlock *)block;
   DEBUG("[PISCSI] RDB found at block %d.\n", i);
   d->c = be32toh(rdb->rdb_Cylinders);
   d->h = be32toh(rdb->rdb_Heads);
   d->s = be32toh(rdb->rdb_Sectors);
   d->num_partitions = 0;
   DEBUG("[PISCSI] RDB - first partition at block %ld.\n", be32toh(rdb->rdb_PartitionList));
   d->block_size = be32toh(rdb->rdb_BlockBytes);
   DEBUG("[PISCSI] Block size: %ld. (%ld)\n", be32toh(rdb->rdb_BlockBytes), d->block_size);
   if (d->rdb)
      free(d->rdb);
   d->rdb = rdb;
   sprintf(d->rdb->rdb_DriveInitName, "z3660_scsi.device");
   ACTIVITY_LED_OFF; // OFF
   return 0;

   no_rdb_found:;
   if (block)
   {
      free(block);
   }

   ACTIVITY_LED_OFF; // OFF
   return -1;
}

void piscsi_refresh_drives() {
   piscsi_num_fs = 0;

   for (int i = 0; i < NUM_FILESYSTEMS; i++) {
      if (filesystems[i].binary_data) {
         DEBUG("Freeing filesystems[%d].binary_data=0x%08lX\n",i,(uint32_t)filesystems[i].binary_data);
         free(filesystems[i].binary_data);
         //            filesystems[i].binary_data = NULL;
      }
      if (filesystems[i].fhb) {
         DEBUG("Freeing filesystems[%d].fhb=0x%08lX\n",i,(uint32_t)filesystems[i].fhb);
         free(filesystems[i].fhb);
         //            filesystems[i].fhb = NULL;
      }
      //        filesystems[i].h_info.current_hunk = 0;
      //        filesystems[i].h_info.reloc_hunks = 0;
      //        filesystems[i].FS_ID = 0;
      //        filesystems[i].handler = 0;
   }
   memset(filesystems, 0x00, sizeof(filesystems));

   rom_cur_fs = 0;

   for (int i = 0; i < 128; i++) {
      memset(partition_names[i], 0x00, 32);
      times_used[i] = 0;
   }
   num_partition_names = 0;

   for (int i = 0; i < NUM_SCSI_UNITS_MAX; i++) {
      for (int j = 0; j < 16; j++) {
         if (devs[i].pb[j]) {
            DEBUG("Freeing devs[%d].pb[%d]=0x%08lX\n",i,j,(uint32_t)devs[i].pb[j]);
            free(devs[i].pb[j]);
            devs[i].pb[j] = NULL;
         }
      }
   }

   for (int i = 0; i < NUM_SCSI_UNITS_MAX; i++) {
      if (devs[i].fd != 0) {
         piscsi_parse_rdb(&devs[i]);
         piscsi_find_partitions(&devs[i]);
         piscsi_find_filesystems(&devs[i]);
      }
   }
}
void check_exist(char *path)
{
   FRESULT ret=f_stat(path,NULL);
   if(ret==FR_NO_FILE)
   {
      if(f_mkdir(path)==FR_OK)
         printf("Created directory %s\n",path);
      else
         printf("Can't create directory %s\n",path);
   }
}
void piscsi_find_filesystems(PISCSI_DEV *d) {
   if (!d->num_partitions)
      return;

   uint8_t fs_found = 0;

   uint8_t *fhb_block = malloc(d->block_size);
   DEBUG("Malloc fhb block=0x%08lX\n",(uint32_t)fhb_block);

   struct FileSysHeaderBlock *fhb = (struct FileSysHeaderBlock *)fhb_block;
   if(d->fd>(FIL *)1)
   {
      f_lseek(d->fd, d->fshd_offs);
      unsigned int n_bytes;
      f_read(d->fd, fhb_block, d->block_size,&n_bytes);
      DEBUG("[FSHD] Read %d bytes (should be %ld)\n",n_bytes,d->block_size);
   }
   else
   {
      //DRESULT res = 
      disk_read(0,fhb_block,d->fshd_offs/d->block_size + d->start_block,1);
   }
   Xil_L1DCacheFlush();
   while ((BE(fhb->fhb_ID) == FS_IDENTIFIER)) {// && (!f_eof(d->fd))) {
      if(d->fd>(FIL *)1)
      {
         if(f_eof(d->fd))
            break;
      }
      char *dosID = (char *)&fhb->fhb_DosType;
#ifdef PISCSI_DEBUG
      uint16_t *fsVer = (uint16_t *)&fhb->fhb_Version;

      DEBUG("[FSHD] FSHD Block found.\n");
      DEBUG("[FSHD] HostID: %ld Next: %ld Size: %ld\n", BE(fhb->fhb_HostID), BE(fhb->fhb_Next), BE(fhb->fhb_SummedLongs));
      DEBUG("[FSHD] Flags: %.8lX DOSType: %c%c%c/%d\n", BE(fhb->fhb_Flags), dosID[0], dosID[1], dosID[2], dosID[3]);
      DEBUG("[FSHD] Version: %d.%d\n", BE16(fsVer[0]), BE16(fsVer[1]));
      DEBUG("[FSHD] Patchflags: %ld Type: %ld\n", BE(fhb->fhb_PatchFlags), BE(fhb->fhb_Type));
      DEBUG("[FSHD] Task: %ld Lock: %ld\n", BE(fhb->fhb_Task), BE(fhb->fhb_Lock));
      DEBUG("[FSHD] Handler: %ld StackSize: %ld\n", BE(fhb->fhb_Handler), BE(fhb->fhb_StackSize));
      DEBUG("[FSHD] Prio: %ld Startup: %ld (%.8lX)\n", BE(fhb->fhb_Priority), BE(fhb->fhb_Startup), BE(fhb->fhb_Startup));
      DEBUG("[FSHD] SegListBlocks: %ld GlobalVec: %ld\n", BE(fhb->fhb_Priority), BE(fhb->fhb_Startup));
      DEBUG("[FSHD] FileSysName: %s\n", fhb->fhb_FileSysName + 1);
#endif

      for (int i = 0; i < NUM_FILESYSTEMS; i++) {
         //           printf("Filesystem %d\n",i);
         //#define DOS7_HACK
#ifdef DOS7_HACK
         //FIXME HACK -> Skip DOS7 because it hangs z3660_scsi.device
#define DOS7 ((uint32_t)0x07534f44L)
         if (DOS7 == fhb->fhb_DosType) {
            DEBUG("[FSHD] File system %c%c%c/%d skipped.\n", dosID[0], dosID[1], dosID[2], dosID[3]);
            if (BE(fhb->fhb_Next) == 0xFFFFFFFF)
               goto fs_done;

            goto skip_fs_load_lseg;
         }
#endif
         if (filesystems[i].FS_ID == fhb->fhb_DosType) {
            DEBUG("[FSHD] File system %c%c%c/%d already loaded. Skipping.\n", dosID[0], dosID[1], dosID[2], dosID[3]);
            if (BE(fhb->fhb_Next) == 0xFFFFFFFF)
               goto fs_done;

            goto skip_fs_load_lseg;
         }
      }
#define ENABLE_LOAD_SEG
#ifdef ENABLE_LOAD_SEG
//      if (load_lseg(d->fshd_offs/d->block_size+1, &filesystems[piscsi_num_fs].binary_data, &filesystems[piscsi_num_fs].h_info, filesystems[piscsi_num_fs].relocs, d->block_size) != -1) {
      if (load_lseg(d, &filesystems[piscsi_num_fs].binary_data, &filesystems[piscsi_num_fs].h_info, filesystems[piscsi_num_fs].relocs, d->block_size) != -1) {
         filesystems[piscsi_num_fs].FS_ID = fhb->fhb_DosType;
         filesystems[piscsi_num_fs].fhb = fhb;
         printf("[FSHD] Loaded and set up file system %d: %c%c%c/%d\n", piscsi_num_fs + 1, dosID[0], dosID[1], dosID[2], dosID[3]);
         //            if(0) // enable or disable filesystem save
         {
            char fs_save_filename[256];
            memset(fs_save_filename, 0x00, 256);
            sprintf(fs_save_filename,DEFAULT_ROOT "data/fs/%c%c%c.%d", dosID[0], dosID[1], dosID[2], dosID[3]);
            FIL save_fs;
            check_exist(DEFAULT_ROOT "data");
            check_exist(DEFAULT_ROOT "data/fs");
            int ret = f_open(&save_fs,fs_save_filename, FA_READ|FA_OPEN_EXISTING);
            if (ret != FR_OK) {
               printf("[FSHD] File system %c%c%c/%d not found in fs storage.\n", dosID[0], dosID[1], dosID[2], dosID[3]);
               ret = f_open(&save_fs,fs_save_filename, FA_READ|FA_WRITE|FA_CREATE_NEW);
               if (ret == FR_OK) {
                  unsigned int n_bytes;
                  f_write(&save_fs,filesystems[piscsi_num_fs].binary_data, filesystems[piscsi_num_fs].h_info.byte_size, &n_bytes);
                  printf("[FSHD] File system pointer %08lX size %ld bytes written %ld.\n", (uint32_t)filesystems[piscsi_num_fs].binary_data, (uint32_t)filesystems[piscsi_num_fs].h_info.byte_size, (uint32_t)n_bytes);
                  f_close(&save_fs);
                  printf("[FSHD] File system %c%c%c/%d saved to fs storage.\n", dosID[0], dosID[1], dosID[2], dosID[3]);
               } else {
                  printf("[FSHD] Failed to save file system to fs storage. (Permission issues?)\n");
               }
            } else {
               f_close(&save_fs);
            }
         }
         piscsi_num_fs++;
      }
#endif
      if (BE(fhb->fhb_Next) == 0xFFFFFFFF)
         goto fs_done;
      skip_fs_load_lseg:;
      fs_found++;
      if(d->fd>(FIL *)1)
      {
         if((((FSIZE_t)BE(fhb->fhb_Next)) * d->block_size)>=d->fd->obj.objsize)
         {
            printf("lseek error!!!\n");
            goto fs_done;
         }
         f_lseek(d->fd, ((FSIZE_t)BE(fhb->fhb_Next)) * d->block_size);
         fhb_block = malloc(d->block_size);
         unsigned int n_bytes;
         f_read(d->fd, fhb_block, d->block_size,&n_bytes);
      }
      else
      {
         fhb_block = malloc(d->block_size);
         //DRESULT res = 
         disk_read (0,fhb_block,((uint64_t)BE(fhb->fhb_Next)) + d->start_block,1);
      }
      fhb = (struct FileSysHeaderBlock *)fhb_block;
      Xil_L1DCacheFlush();
      Xil_L2CacheFlush();
   }

   if (!fs_found) {
      DEBUG("[!!!FSHD] No file systems found on hard drive!\n");
   }

   fs_done:;
   /* They will be free on piscsi_refresh_drives()
   if (fhb_block)
    {
       DEBUG("Freeing fhb block=0x%08lX\n",(uint32_t)fhb_block);
        free(fhb_block);
    }
    */
}

PISCSI_DEV *piscsi_get_dev(uint8_t index) {
   return &devs[index];
}

FIL fd[16];

int piscsi_map_drive(char *filename, uint8_t index, uint64_t p0_Start, uint64_t p0_Len, uint8_t is_cd) {
   if (index > NUM_SCSI_UNITS_MAX) {
      if(index<8)
         printf("[PISCSI] Drive index %d out of range.\nUnable to map file %s to drive.\n", index, filename);
      else
         printf("[PISCSI] Drive index %d out of range.\n", index);
      return -1;
   }

   PISCSI_DEV *d = &devs[index];

   FIL *tmp_fd=&fd[index];
   if(index<8)
   {
      // A CD-ROM is read-only media: open its backing image without write access.
      int ret = f_open(tmp_fd,filename, is_cd ? (FA_READ|FA_OPEN_EXISTING) : (FA_READ|FA_WRITE|FA_OPEN_EXISTING));
      if (ret != FR_OK) {
         printf("[PISCSI] Failed to open file %s, could not map drive %d.\n", filename, index);
         return -1;
      }

      char hdfID[512];
      memset(hdfID, 0x00, 512);
      unsigned int n_bytes;
      f_read(tmp_fd, hdfID, 512,&n_bytes);
      Xil_L1DCacheFlush();
      hdfID[3] = '\0';
      if (strcmp(hdfID, "DOS") == 0 || strcmp(hdfID, "PFS") == 0 || strcmp(hdfID, "PDS") == 0 || strcmp(hdfID, "SFS") == 0) {
         printf("[!!!PISCSI] The disk image %s is a UAE Single Partition Hardfile!\n", filename);
         printf("[!!!PISCSI] WARNING: PiSCSI does NOT support UAE Single Partition Hardfiles!\n");
         printf("[!!!PISCSI] PLEASE check the PiSCSI readme file in the GitHub repo for more information.\n");
         printf("[!!!PISCSI] If this is merely an empty or placeholder file you've created to partition and format on the Amiga, please disregard this warning message.\n");
      }

      FSIZE_t file_size = f_size(tmp_fd);//lseek(tmp_fd, 0, SEEK_END);
      d->fs = file_size;
      d->fd = tmp_fd;
      f_lseek(d->fd, 0);
      printf("[PISCSI] Map %d: [%s] - %llu bytes.\n", index, filename, file_size);

      if (is_cd) {
         // Raw ISO/UDF optical image: a bare CD image has no Amiga RDB, so bypass the
         // RDB scan entirely. Report a read-only 2048-byte-block CD-ROM: the READ
         // CAPACITY / BLOCKS path returns d->fs / d->block_size, and pdt 0x05 marks it
         // optical for the CDB decoders. Benign non-zero CHS keeps the geometry maths
         // (and any divide by heads*sectors) away from a divide-by-zero.
         d->block_size = 2048;
         d->pdt = 0x05;
         d->h = 16;
         d->s = 63;
         d->c = (file_size / d->block_size) / (d->s * d->h);
         if (d->c == 0)
            d->c = 1;
         printf("[PISCSI] Map %d is a CD-ROM: %llu blocks of %ld bytes.\n", index, file_size / d->block_size, d->block_size);
      }
      else if (piscsi_parse_rdb(d) == -1) {
         printf("[PISCSI] No RDB found on disk, making up some CHS values.\n");
         d->h = 16;
         d->s = 63;
         d->c = (file_size / 512) / (d->s * d->h);
         d->block_size = 512;
      }
   }
   else
   {
      d->fs = p0_Len * 512;
      d->start_block = p0_Start;
      d->fd = (FIL *)1;
      printf("[PISCSI] Map %d: %llu bytes.\n", index, p0_Len*512);

      if (piscsi_parse_rdb(d) == -1) {
         printf("[PISCSI] No RDB found on disk, making up some CHS values.\n");
         d->h = 16;
         d->s = 63;
         d->c = p0_Len / (d->s * d->h);
         d->block_size = 512;
         return -1;
      }
   }
   DEBUG("[PISCSI] CHS: %ld %d %d\n", d->c, d->h, d->s);

   DEBUG("Finding partitions.\n");
   piscsi_find_partitions(d);
   DEBUG("Finding file systems.\n");
   piscsi_find_filesystems(d);
   DEBUG("Done file systems.\n");

   if(d->fd>(FIL *)1) // only for hdf files
   {
      DEBUG("Enabling fast seek.\n");
      d->fd->cltbl = d->SeekTbl;         // Enable fast seek (set address of buffer)

      d->SeekTbl[0] = sizeof d->SeekTbl / sizeof d->SeekTbl[0];   // Buffer size
      int res = f_lseek(d->fd, CREATE_LINKMAP);   // Create link map table
      if (res == FR_OK) {
         DEBUG("[FASTSEEK %d] %lu clusters, ",index, (d->fd->obj.fs->n_fatent - 1) );
         DEBUG((d->SeekTbl[0] > 4) ? "fragmented in %ld.\n" : "contiguous.\n", d->SeekTbl[0] / 2 - 1);
         DEBUG("[FASTSEEK %d] %lu items used.\n",index, d->SeekTbl[0]);
      }
      else {
         // The link map table was not created.  FatFs writes the terminating zero
         // only in the success path of f_lseek(CREATE_LINKMAP), so what is left in
         // SeekTbl is truncated and unterminated; keeping it installed would let
         // clmt_clust() run off the end of the table.  Uninstall it so FatFs falls
         // back to the generic cluster-chain walk.
         d->fd->cltbl = NULL;
         if (res == FR_NOT_ENOUGH_CORE)
         {
            printf("[FASTSEEK %d] %lu items required to create the link map table, fast seek disabled.\n",index, d->SeekTbl[0]);
            printf("[FASTSEEK %d] Increase PISCSI_MAX_FASTSEEK_ITEMS in scsi.h and recompile.\n",index);
         }
         else
            printf("[FASTSEEK %d] could not create the link map table (f_lseek returned %d), fast seek disabled.\n",index, res);
      }
   }
   DEBUG("Done partitions.\n");
   return 0;
}

void piscsi_unmap_drive(uint8_t index) {
   if (devs[index].fd != 0) {
      DEBUG("[PISCSI] Unmapped drive %d.\n", index);
      if(index<8)
         f_close (devs[index].fd);
      devs[index].fd = 0;
   }
}

char *io_cmd_name(int index) {
   switch (index) {
   case SCSI_CMD_INVALID: return "INVALID";
   case SCSI_CMD_RESET: return "RESET";
   case SCSI_CMD_READ: return "READ";
   case SCSI_CMD_WRITE: return "WRITE";
   case SCSI_CMD_UPDATE: return "UPDATE";
   case SCSI_CMD_CLEAR: return "CLEAR";
   case SCSI_CMD_STOP: return "STOP";
   case SCSI_CMD_START: return "START";
   case SCSI_CMD_FLUSH: return "FLUSH";
   case TD_MOTOR: return "TD_MOTOR";
   case TD_SEEK: return "SEEK";
   case TD_FORMAT: return "FORMAT";
   case TD_REMOVE: return "REMOVE";
   case TD_CHANGENUM: return "CHANGENUM";
   case TD_CHANGESTATE: return "CHANGESTATE";
   case TD_PROTSTATUS: return "PROTSTATUS";
   case TD_RAWREAD: return "RAWREAD";
   case TD_RAWWRITE: return "RAWWRITE";
   case TD_GETDRIVETYPE: return "GETDRIVETYPE";
   case TD_GETNUMTRACKS: return "GETNUMTRACKS";
   case TD_ADDCHANGEINT: return "ADDCHANGEINT";
   case TD_REMCHANGEINT: return "REMCHANGEINT";
   case TD_GETGEOMETRY: return "GETGEOMETRY";
   case TD_EJECT: return "EJECT";
   case TD_LASTCOMM: return "LASTCOMM/READ64";
   case TD_WRITE64: return "WRITE64";
   case HD_SCSICMD: return "HD_SCSICMD";
   case NSCMD_DEVICEQUERY: return "NSCMD_DEVICEQUERY";
   case NSCMD_TD_READ64: return "NSCMD_TD_READ64";
   case NSCMD_TD_WRITE64: return "NSCMD_TD_WRITE64";
   case NSCMD_TD_FORMAT64: return "NSCMD_TD_FORMAT64";

   default:
      return "[!!!PISCSI] Unhandled IO command";
   }
}

#define GETSCSINAME(a) case a: return ""#a"";
#define SCSIUNHANDLED(a) return "[!!!PISCSI] Unhandled SCSI command "#a"";

char *scsi_cmd_name(int index) {
   switch(index) {
   GETSCSINAME(SCSICMD_TEST_UNIT_READY);
   GETSCSINAME(SCSICMD_INQUIRY);
   GETSCSINAME(SCSICMD_READ_6);
   GETSCSINAME(SCSICMD_WRITE_6);
   GETSCSINAME(SCSICMD_READ_10);
   GETSCSINAME(SCSICMD_WRITE_10);
   GETSCSINAME(SCSICMD_READ_CAPACITY_10);
   GETSCSINAME(SCSICMD_MODE_SENSE_6);
   GETSCSINAME(SCSICMD_READ_DEFECT_DATA_10);
   default:
      return "[!!!PISCSI] Unhandled SCSI command";
   }
}

void print_piscsi_debug_message(int index) {
   int32_t r = 0;

   switch (index) {
   case DBG_INIT:
      DEBUG("[PISCSI] Initializing devices.\n");
      break;
   case DBG_OPENDEV:
      if (piscsi_dbg[0] != 255) {
         DEBUG("[PISCSI] Opening device %ld (%ld). Flags: %ld (%.2lX)\n", piscsi_dbg[0], piscsi_dbg[2], piscsi_dbg[1], piscsi_dbg[1]);
      }
      break;
   case DBG_CLEANUP:
      DEBUG("[PISCSI] Cleaning up.\n");
      break;
   case DBG_CHS:
      DEBUG("[PISCSI] C/H/S: %ld / %ld / %ld\n", piscsi_dbg[0], piscsi_dbg[1], piscsi_dbg[2]);
      break;
   case DBG_BEGINIO:
      DEBUG("[PISCSI] BeginIO: io_Command: %ld (%s) - io_Flags = %ld - quick: %ld\n", piscsi_dbg[0], io_cmd_name(piscsi_dbg[0]), piscsi_dbg[1], piscsi_dbg[2]);
      break;
   case DBG_ABORTIO:
      DEBUG("[PISCSI] AbortIO!\n");
      break;
   case DBG_SCSICMD:
      DEBUG("[PISCSI] SCSI Command %ld (%s)\n", piscsi_dbg[1], scsi_cmd_name(piscsi_dbg[1]));
      DEBUG("Len: %ld - %.2lX %.2lX %.2lX - Command Length: %ld\n", piscsi_dbg[0], piscsi_dbg[1], piscsi_dbg[2], piscsi_dbg[3], piscsi_dbg[4]);
      break;
   case DBG_SCSI_UNKNOWN_MODESENSE:
      DEBUG("[!!!PISCSI] SCSI: Unknown modesense %.4lX\n", piscsi_dbg[0]);
      break;
   case DBG_SCSI_UNKNOWN_COMMAND:
      DEBUG("[!!!PISCSI] SCSI: Unknown command %.4lX\n", piscsi_dbg[0]);
      break;
   case DBG_SCSIERR:
      DEBUG("[!!!PISCSI] SCSI: An error occured: %.4lX\n", piscsi_dbg[0]);
      break;
   case DBG_IOCMD:
      DEBUG_TRIVIAL("[PISCSI] IO Command %ld (%s)\n", piscsi_dbg[0], io_cmd_name(piscsi_dbg[0]));
      break;
   case DBG_IOCMD_UNHANDLED:
      DEBUG("[!!!PISCSI] WARN: IO command %.4lX (%s) is unhandled by driver.\n", piscsi_dbg[0], io_cmd_name(piscsi_dbg[0]));
      break;
   case DBG_SCSI_FORMATDEVICE:
      DEBUG("[PISCSI] Get SCSI FormatDevice MODE SENSE.\n");
      break;
   case DBG_SCSI_RDG:
      DEBUG("[PISCSI] Get SCSI RDG MODE SENSE.\n");
      break;
   case DBG_SCSICMD_RW10:
#ifdef PISCSI_DEBUG
      r = 0;//get_mapped_item_by_address(cfg, piscsi_dbg[0]);
      struct SCSICmd_RW10 *rwdat = NULL;
      char data[10];
      if (r != -1) {
         uint32_t addr = piscsi_dbg[0];// - cfg->map_offset[r];
         rwdat = (struct SCSICmd_RW10 *)addr;//(&cfg->map_data[r][addr]);
      }
      else {
         DEBUG_TRIVIAL("[RW10] scsiData: %.8lX\n", piscsi_dbg[0]);
         for (int i = 0; i < 10; i++) {
            data[i] = read8(piscsi_dbg[0] + i);
         }
         rwdat = (struct SCSICmd_RW10 *)data;
      }
      if (rwdat) {
         DEBUG_TRIVIAL("[RW10] CMD: %.2X\n", rwdat->opcode);
         DEBUG_TRIVIAL("[RW10] RDP: %.2X\n", rwdat->rdprotect_flags);
         DEBUG_TRIVIAL("[RW10] Block: %ld (%ld)\n", rwdat->block, BE(rwdat->block));
         DEBUG_TRIVIAL("[RW10] Res_Group: %.2X\n", rwdat->res_groupnum);
         DEBUG_TRIVIAL("[RW10] Len: %d (%d)\n", rwdat->len, BE16(rwdat->len));
      }
#endif
      break;
   case DBG_SCSI_DEBUG_MODESENSE_6:
      DEBUG_TRIVIAL("[PISCSI] SCSI ModeSense debug. Data: %.8lX\n", piscsi_dbg[0]);
      r = 0;//get_mapped_item_by_address(cfg, piscsi_dbg[0]);
      if (r != -1) {
#ifdef PISCSI_DEBUG
         uint32_t addr = piscsi_dbg[0];// - cfg->map_offset[r];
         struct SCSICmd_ModeSense6 *sense = (struct SCSICmd_ModeSense6 *)addr;//(&cfg->map_data[r][addr]);
         DEBUG_TRIVIAL("[SenseData] CMD: %.2X\n", sense->opcode);
         DEBUG_TRIVIAL("[SenseData] DBD: %d\n", sense->reserved_dbd & 0x04);
         DEBUG_TRIVIAL("[SenseData] PC: %d\n", (sense->pc_pagecode & 0xC0 >> 6));
         DEBUG_TRIVIAL("[SenseData] PageCodes: %.2X %.2X\n", (sense->pc_pagecode & 0x3F), sense->subpage_code);
         DEBUG_TRIVIAL("[SenseData] AllocLen: %d\n", sense->alloc_len);
         DEBUG_TRIVIAL("[SenseData] Control: %.2X (%d)\n", sense->control, sense->control);
#endif
      }
      else {
         DEBUG("[!!!PISCSI] ModeSense data not immediately available.\n");
      }
      break;
   default:
      printf("[!!!PISCSI] No debug message available for index %d.\n", index);
      break;
   }
}

#define DEBUGME_SIMPLE(i, s) case i: DEBUGME(s); break;
//#define DEBUGME printf
#define DEBUGME(...)
void piscsi_debugme(uint32_t index) {
   switch (index) {
   DEBUGME_SIMPLE(1, "[PISCSI-DEBUGME] Arrived at DiagEntry.\n");
   DEBUGME_SIMPLE(2, "[PISCSI-DEBUGME] Arrived at BootEntry, for some reason.\n");
   DEBUGME_SIMPLE(3, "[PISCSI-DEBUGME] Init: Interrupt disable.\n");
   DEBUGME_SIMPLE(4, "[PISCSI-DEBUGME] Init: Copy/reloc driver.\n");
   DEBUGME_SIMPLE(5, "[PISCSI-DEBUGME] Init: InitResident.\n");
   DEBUGME_SIMPLE(7, "[PISCSI-DEBUGME] Init: Begin partition loop.\n");
   DEBUGME_SIMPLE(8, "[PISCSI-DEBUGME] Init: Partition loop done. Cleaning up and returning to Exec.\n");
   DEBUGME_SIMPLE(9, "[PISCSI-DEBUGME] Init: Load file systems.\n");
   DEBUGME_SIMPLE(10, "[PISCSI-DEBUGME] Init: AllocMem for resident.\n");
   DEBUGME_SIMPLE(11, "[PISCSI-DEBUGME] Init: Checking if resident is loaded.\n");
   DEBUGME_SIMPLE(22, "[PISCSI-DEBUGME] Arrived at BootEntry.\n");
   DEBUGME_SIMPLE(33, "[PISCSI-DEBUGME] FileSystem.resource not available, creating.\n");
   DEBUGME_SIMPLE(34, "[PISCSI-DEBUGME] FSLoop.\n");
   DEBUGME_SIMPLE(37, "[PISCSI-DEBUGME] FSDone.\n");
   DEBUGME_SIMPLE(38, "[PISCSI-DEBUGME] AddDosNode\n");
   DEBUGME_SIMPLE(39, "[PISCSI-DEBUGME] AllocMem size\n");
   DEBUGME_SIMPLE(40, "[PISCSI-DEBUGME] AllocMem attributes\n");
   /* Floppy boot ROM pass. These print only when the boot ROM writes the
    * index to PISCSI_CMD_DEBUGME (0x30), which is what those move.l #n/
    * lines in scsi/bootrom.asm do. */
   DEBUGME_SIMPLE(50, "[PISCSI-DEBUGME] FLP: LoadFloppyDriver entered.\n");
   DEBUGME_SIMPLE(51, "[PISCSI-DEBUGME] FLP: already resident, skipping.\n");
   DEBUGME_SIMPLE(52, "[PISCSI-DEBUGME] FLP: AllocMem for floppy driver failed.\n");
   DEBUGME_SIMPLE(53, "[PISCSI-DEBUGME] FLP: asking ARM to copy+reloc the driver.\n");
   DEBUGME_SIMPLE(54, "[PISCSI-DEBUGME] FLP: InitResident on the floppy driver.\n");
   DEBUGME_SIMPLE(55, "[PISCSI-DEBUGME] FLP: entering slot loop.\n");
   DEBUGME_SIMPLE(56, "[PISCSI-DEBUGME] FLP: MakeDosNode for a slot.\n");
   DEBUGME_SIMPLE(57, "[PISCSI-DEBUGME] FLP: AddBootNode for a slot.\n");
   DEBUGME_SIMPLE(58, "[PISCSI-DEBUGME] FLP: all slots done, closing expansion.library.\n");
   DEBUGME_SIMPLE(59, "[PISCSI-DEBUGME] FLP: returning to Init (rts).\n");
   DEBUGME_SIMPLE(41, "[PISCSI-DEBUGME] AllocMem()\n");
   DEBUGME_SIMPLE(45, "[PISCSI-DEBUGME] FSNext.\n");
   DEBUGME_SIMPLE(390, "[PISCSI-DEBUGME] No entries.\n");
   DEBUGME_SIMPLE(480, "[PISCSI-DEBUGME] AlreadyLoaded.\n");
   DEBUGME_SIMPLE(800, "[PISCSI-DEBUGME] Cleaning Load exec base.\n");
   DEBUGME_SIMPLE(801, "[PISCSI-DEBUGME] Closing library.\n");
   DEBUGME_SIMPLE(802, "[PISCSI-DEBUGME] Library closed.\n");
   DEBUGME_SIMPLE(803, "[PISCSI-DEBUGME] Delay.\n");
   DEBUGME_SIMPLE(804, "[PISCSI-DEBUGME] Re-enable Interrupts.\n");
   DEBUGME_SIMPLE(805, "[PISCSI-DEBUGME] Return Success.\n");
   case 30:
      DEBUGME("[PISCSI-DEBUGME] LoadFileSystems: Opening FileSystem.resource.\n");
      rom_cur_fs = 0;
      break;
   case 31:
      DEBUGME("[PISCSI-DEBUGME] OpenResource result: %ld (%08lX)\n", piscsi_u32_read[1], piscsi_u32_read[1]);
      break;
   case 32:
      DEBUGME("[PISCSI-DEBUGME] Could not open FileSystem.resource!\n");
      break;
   case 35:
      DEBUGME("[PISCSI-DEBUGME] stuff output\n");
      break;
   case 36:
      DEBUGME("[PISCSI-DEBUGME] Debug pointers: %.8lX %.8lX %.8lX %.8lX\n", piscsi_u32_read[0], piscsi_u32_read[1], piscsi_u32_read[2], piscsi_u32_read[3]);
      break;
   default:
      DEBUGME("[!!!PISCSI-DEBUGME] No debugme message for index %ld!\n", index);
      break;
   }
}
void read_disk(PISCSI_DEV *d,uint8_t *map,uint32_t blocks_to_read)
{
   uint32_t block_count=0;
   uint32_t blocks_to_read_copy=blocks_to_read;
   while(blocks_to_read_copy>0)
   {
#define MAX_BLOCKS_AT_ONCE 4096
      int blocks=blocks_to_read_copy>MAX_BLOCKS_AT_ONCE?MAX_BLOCKS_AT_ONCE:blocks_to_read_copy;
      DRESULT res = disk_read(0,(uint8_t *)map+block_count*d->block_size,d->lba + d->start_block+block_count,blocks);
      if(res!=RES_OK)
      {
         printf("SCSI ERROR!!! disk_read result=%d\n",res);
         printf("SCSI ERROR!!! block count=%ld\n",blocks_to_read);
      }
      blocks_to_read_copy-=blocks;
      block_count+=blocks;
   }
}
void write_disk(PISCSI_DEV *d,uint8_t *map,uint32_t blocks_to_write)
{
   uint32_t block_count=0;
   uint32_t blocks_to_write_copy=blocks_to_write;
   while(blocks_to_write_copy>0)
   {
      int blocks=blocks_to_write_copy>MAX_BLOCKS_AT_ONCE?MAX_BLOCKS_AT_ONCE:blocks_to_write_copy;
      DRESULT res = disk_write(0,(uint8_t *)map+block_count*d->block_size,d->lba + d->start_block+block_count,blocks);
      if(res!=RES_OK)
      {
         printf("SCSI ERROR!!! disk_write result=%d\n",res);
         printf("SCSI ERROR!!! block count=%ld\n",blocks_to_write);
      }
      blocks_to_write_copy-=blocks;
      block_count+=blocks;
   }

}
/* A failed f_lseek leaves fp->fptr where the previous request ended (or part way
 * through a walk), so the f_read / f_write that used to follow transferred the
 * wrong sectors and reported success. The mailbox has no per-request status, so a
 * failed request is refused: nothing is transferred, used_dma is 0 so the guest
 * copies nothing out of the bounce window, and the failure is printed. Rate
 * limited (first eight, then every 1024th) because this runs while the guest
 * waits on the bus cycle. */
static uint32_t piscsi_fail_count = 0;

static void piscsi_request_failed(const char *what, uint32_t unit, int res, uint32_t lba)
{
   used_dma = 0;
   piscsi_fail_count++;
   if(piscsi_fail_count <= 8 || (piscsi_fail_count & 0x3FF) == 0)
      printf("SCSI ERROR!!! %s res=%d unit=%lu lba=%lu -- request refused (failure #%lu)\n",
         what, res, (unsigned long)unit, (unsigned long)lba,
         (unsigned long)piscsi_fail_count);
}

/* The drive index of a READ/WRITE command comes straight from the command register the guest
 * writes: it is not a value the firmware controls, and devs[] has NUM_SCSI_UNITS_MAX entries.
 * Indexing it unbounded aborted the ARM - handle_piscsi_reg_write did `d = &devs[val]` with
 * val = 6405120 and the `ldr r3,[r8,#24]` that reads d->fd went to 0x63A9DF18, outside DDR, so
 * the Cortex-A9 raised a data abort and the firmware hard-rebooted in the middle of a command. */
static int piscsi_unit_ok(uint32_t unit, const char *what)
{
   if (unit < NUM_SCSI_UNITS_MAX)
      return 1;
   printf("[PISCSI] %s for unit %lu ignored: only %u units\n",
          what, (unsigned long)unit, (unsigned)NUM_SCSI_UNITS_MAX);
   return 0;
}

void handle_piscsi_reg_write(uint32_t addr, uint32_t val, uint8_t type) {
   ACTIVITY_LED_ON; // ON
//   printf("[PISCSI-TRACE] W SEQ=%lu cmd=0x%03lX val=0x%08lX type=%d\n", ++piscsi_seq, addr, val, type);
   uint32_t map;
#ifndef PISCSI_DEBUG
   if (type) {}
#endif

   PISCSI_DEV *d = &devs[piscsi_cur_drive];

   uint16_t cmd = addr;
   switch (cmd) {
   case PISCSI_CMD_READ64:
   case PISCSI_CMD_READ:
   case PISCSI_CMD_READBYTES:
      if (!piscsi_unit_ok(val, "READ"))
         break;
      d = &devs[val];
      if (d->fd == 0) {
         DEBUG("[!!!PISCSI] BUG: Attempted read from unmapped drive %ld.\n", val);
         break;
      }

      if (cmd == PISCSI_CMD_READBYTES) {
         DEBUG("[PISCSI-%ld] %ld byte READBYTES from block %ld to address %.8lX\n", val, piscsi_u32_read[1], piscsi_u32_read[0] / d->block_size, piscsi_u32_read[2]);
         uint32_t src = piscsi_u32_read[0];
         d->lba = (src / d->block_size);
         if(d->fd>(FIL *)1)
         {
            if(src + piscsi_u32_read[1] > d->fd->obj.objsize)
            {
               printf("SCSI ERROR!!! READBYTES out of range: src=%ld size=%ld objsize=%llu\n", src, piscsi_u32_read[1], (unsigned long long)d->fd->obj.objsize);
               piscsi_error = SCSIERR_ADDRESS;
               break;
            }
            FRESULT sres=f_lseek(d->fd, src);
            if(sres!=FR_OK)
            {
               piscsi_request_failed("READBYTES f_lseek", val, sres, d->lba);
               piscsi_error = SCSIERR_ADDRESS;
               break;
            }
         }
      }
      else if (cmd == PISCSI_CMD_READ) {
         DEBUG("[PISCSI-%ld] %ld byte READ from block %ld to address %.8lX\n", val, piscsi_u32_read[1], piscsi_u32_read[0], piscsi_u32_read[2]);
         uint32_t src = piscsi_u32_read[0];
         d->lba = src;
         if(d->fd>(FIL *)1)
         {
            if((((FSIZE_t)src) * d->block_size) + piscsi_u32_read[1] > d->fd->obj.objsize)
            {
               printf("SCSI ERROR!!! READ out of range: block=%lu size=%ld objsize=%llu\n", src, piscsi_u32_read[1], (unsigned long long)d->fd->obj.objsize);
               piscsi_error = SCSIERR_ADDRESS;
               break;
            }
            FRESULT sres=f_lseek(d->fd, (((FSIZE_t)src) * d->block_size));
            if(sres!=FR_OK)
            {
               piscsi_request_failed("READ f_lseek", val, sres, d->lba);
               piscsi_error = SCSIERR_ADDRESS;
               break;
            }
         }
      }
      else {
         FSIZE_t src = piscsi_u32_read[3];
         src = (src << 32) | piscsi_u32_read[0];
         DEBUG("[PISCSI-%ld] %ld byte READ64 from offset %lld to address %.8lX\n", val, piscsi_u32_read[1], (src / d->block_size), piscsi_u32_read[2]);
         d->lba = (src / d->block_size);
         if(d->fd>(FIL *)1)
         {
            if(src + piscsi_u32_read[1] > d->fd->obj.objsize)
            {
               printf("SCSI ERROR!!! READ64 out of range: src=%llu size=%ld objsize=%llu\n", (unsigned long long)src, piscsi_u32_read[1], (unsigned long long)d->fd->obj.objsize);
               piscsi_error = SCSIERR_ADDRESS;
               break;
            }
            FRESULT sres=f_lseek(d->fd, src);
            if(sres!=FR_OK)
            {
               piscsi_request_failed("READ64 f_lseek", val, sres, d->lba);
               piscsi_error = SCSIERR_ADDRESS;
               break;
            }
         }
      }

      map = piscsi_u32_read[2];//get_mapped_data_pointer_by_address(cfg, piscsi_u32_read[2]);
      if ( (config.cpu_ram        && (map>=0x08000000) && (map<0x10000000))
         ||(config.autoconfig_ram && (map>=0x40000000) && (map<0x50000000))
      )
      {
         if(map>=0x40000000) map-=(0x40000000-0x20000000);
         DEBUG("[PISCSI-%ld] \"DMA\" Read goes to mapped range 0x%08lX.\n", val, map);
         used_dma=0;
         /* Direct-DMA read coherency: the destination is guest RAM the 68k side may
          * have written recently. Core1 cleans its whole L1 at trigger time (main.cc
          * write_scsi_register READ case), which PARKS those stale dirty lines in the
          * shared PL310 L2. The SD controller's DMA writes DRAM *below* the L2, and
          * XSdPs_ReadPolled (sdps_v4_2) only invalidates the range AFTER the transfer
          * -- so a stale dirty L2 line written back during the multi-ms transfer lands
          * in DRAM ON TOP of the freshly DMA-ed bytes (observed on real HW: the UFS
          * superblock read returning old guest-memory content).
          * Invalidate the range from L1+L2 BEFORE the transfer so nothing stale can be
          * written back over it. Unaligned edge lines are clean+invalidated by the BSP
          * (xil_cache.c), preserving neighbours of odd driver buffers; the sdps
          * post-transfer invalidate then covers lines speculatively re-fetched while
          * the DMA ran. */
         Xil_L1DCacheInvalidateRange((INTPTR)map, piscsi_u32_read[1]);
         if(d->fd>(FIL *)1)
         {
            unsigned int n_bytes;
            FRESULT res=f_read(d->fd, (uint8_t *)map, piscsi_u32_read[1],&n_bytes);
            if(res!=FR_OK)
            {
               printf("SCSI ERROR!!! f_read result=%d\n",res);
               printf("SCSI ERROR!!! d->fd->obj=%ld\n",(uint32_t)&d->fd->obj);
            }
            DEBUG("            Bytes read %d\n",n_bytes);
            if(n_bytes!=piscsi_u32_read[1])
            {
               printf("SCSI ERROR!!! bytes_to_read=%ld, bytes_read=%d\n",piscsi_u32_read[1],n_bytes);
               printf("SCSI ERROR!!! d->fd=%ld\n",(uint32_t)d->fd);
            }
         }
         else
         {
            uint32_t blocks_to_read=piscsi_u32_read[1]/ d->block_size;
            read_disk(d,(uint8_t *)map,blocks_to_read);
         }
      } else {
         DEBUG("[PISCSI-%ld] No mapped range found for read.\n", val);
         DEBUG("Begin data read from disk: 0x%08lX to 0x%08lX\n",piscsi_u32_read[0],piscsi_u32_read[2]);
         if(piscsi_u32_read[1]>=0x180000)
            printf("ERROR SCSI read length>0x180000 (0x%08lX)\n",piscsi_u32_read[1]);
         uint8_t *buffer=(uint8_t *)SCSI_NO_DMA_ADDRESS;
         used_dma = piscsi_u32_read[2];
         if(d->fd>(FIL *)1)
         {
            unsigned int n_bytes;
            FRESULT res=f_read(d->fd, buffer, piscsi_u32_read[1], &n_bytes);
            if(res!=FR_OK)
               printf("SCSI ERROR!!! f_read result=%d\n",res);
            DEBUG("            Bytes read %d\n",n_bytes);
            if(n_bytes!=piscsi_u32_read[1])
            {
               printf("SCSI ERROR!!! bytes_to_read=%ld, bytes_read=%d\n",piscsi_u32_read[1],n_bytes);
               printf("SCSI ERROR!!! d->fd=%ld\n",(uint32_t)d->fd);
            }
         }
         else
         {
            uint32_t blocks_to_read=piscsi_u32_read[1]/ d->block_size;
            read_disk(d,(uint8_t *)buffer,blocks_to_read);
         }
      }
      Xil_L1DCacheFlush();
      break;
   case PISCSI_CMD_WRITE64:
   case PISCSI_CMD_WRITE:
   case PISCSI_CMD_WRITEBYTES:
      if (!piscsi_unit_ok(val, "WRITE"))
         break;
      d = &devs[val];
      if(val != piscsi_cur_drive)
      {
         printf("[PISCSI] Warning val=%ld piscsi_cur_drive=%d\n",val,piscsi_cur_drive);
         printf("[PISCSI] Command cmd=%d\n",cmd);
      }
      if (d->fd == 0) {
         DEBUG("[!!!PISCSI] BUG: Attempted write to unmapped drive %ld.\n", val);
         break;
      }

      if (cmd == PISCSI_CMD_WRITEBYTES) {
         DEBUG("[PISCSI-%ld] %ld byte WRITEBYTES to block %ld from address %.8lX\n", val, piscsi_u32_write[1], piscsi_u32_write[0] / d->block_size, piscsi_u32_write[2]);
         uint32_t src = piscsi_u32_write[0];
         d->lba = (src / d->block_size);
         if(d->fd>(FIL *)1)
         {
            if((FSIZE_t)src + piscsi_u32_write[1] > d->fd->obj.objsize)
            {
               printf("SCSI ERROR!!! WRITEBYTES out of range: src=%ld size=%ld objsize=%llu\n", src, piscsi_u32_write[1], (unsigned long long)d->fd->obj.objsize);
               piscsi_error = SCSIERR_ADDRESS;
               break;
            }
            FRESULT sres=f_lseek(d->fd, src);
            if(sres!=FR_OK)
            {
               piscsi_request_failed("WRITEBYTES f_lseek", val, sres, d->lba);
               piscsi_error = SCSIERR_ADDRESS;
               break;
            }
         }
      }
      else if (cmd == PISCSI_CMD_WRITE) {
         DEBUG("[PISCSI-%ld] %ld byte WRITE to block %ld from address %.8lX\n", val, piscsi_u32_write[1], piscsi_u32_write[0], piscsi_u32_write[2]);
         d->lba = piscsi_u32_write[0];
         if(d->fd>(FIL *)1)
         {
            FSIZE_t fpos=(((FSIZE_t)piscsi_u32_write[0]) * d->block_size);
            if(fpos + piscsi_u32_write[1] > d->fd->obj.objsize)
            {
               printf("SCSI ERROR!!! WRITE out of range: block=%lu size=%ld objsize=%llu\n", piscsi_u32_write[0], piscsi_u32_write[1], (unsigned long long)d->fd->obj.objsize);
               piscsi_error = SCSIERR_ADDRESS;
               break;
            }
            FRESULT sres=f_lseek(d->fd, fpos);
            if(sres!=FR_OK)
            {
               piscsi_request_failed("WRITE f_lseek", val, sres, d->lba);
               piscsi_error = SCSIERR_ADDRESS;
               break;
            }
         }
      }
      else {
         FSIZE_t src = piscsi_u32_write[3];
         src = (src << 32) | piscsi_u32_write[0];
         DEBUG("[PISCSI-%ld] %ld byte WRITE64 to block %lld from address %.8lX\n", val, piscsi_u32_write[1], (src / d->block_size), piscsi_u32_write[2]);
         d->lba = (src / d->block_size);
         if(d->fd>(FIL *)1)
         {
            if(src + piscsi_u32_write[1] > d->fd->obj.objsize)
            {
               printf("SCSI ERROR!!! WRITE64 out of range: src=%llu size=%ld objsize=%llu\n", (unsigned long long)src, piscsi_u32_write[1], (unsigned long long)d->fd->obj.objsize);
               piscsi_error = SCSIERR_ADDRESS;
               break;
            }
            FRESULT sres=f_lseek(d->fd, src);
            if(sres!=FR_OK)
            {
               piscsi_request_failed("WRITE64 f_lseek", val, sres, d->lba);
               piscsi_error = SCSIERR_ADDRESS;
               break;
            }
         }
      }

      map = piscsi_u32_write[2];//get_mapped_data_pointer_by_address(cfg, piscsi_u32_write[2]);
      if ( ((map>=0x08000000) && (map<0x10000000) && config.cpu_ram)
            ||((map>=0x40000000) && (map<0x50000000) && config.autoconfig_ram)
      )
      {
         if(map>=0x40000000) map-=0x20000000;
         DEBUG("[PISCSI-%ld] \"DMA\" Write comes from mapped range 0x%08lX.\n", val, map);
         used_dma=0;
         /* Direct-DMA write coherency: who wrote these bytes decides what the maintenance is.
          *
          * Emulator: core1 wrote them, so its trigger-time L1 clean moved them only as far as
          * the shared PL310 L2. The SD controller's write DMA reads DRAM *below* the L2, and
          * XSdPs_WritePolled (sdps_v4_2) performs NO cache maintenance at all - without this
          * clean, every direct write would put STALE DRAM bytes on the disk.
          *
          * Real CPU (the 060): it wrote straight into DDR over the bus and never touched the
          * ARM's caches, so whatever the ARM still holds for that range is older than the
          * guest's data and cleaning it would push those stale bytes ON TOP of what the guest
          * just wrote - the disk would take the ARM's copy instead of the guest's. Invalidate:
          * drop them, and let every reader come from DDR, where the guest's bytes are. Flushing
          * here was the emulator's rule applied to the wrong master. */
         if (bootmode_is_emulator (config.boot_mode))
            Xil_L1DCacheFlushRange((INTPTR)map, piscsi_u32_write[1]);
         else
            Xil_DCacheInvalidateRange((INTPTR)map, piscsi_u32_write[1]);
         if(d->fd>(FIL *)1)
         {
            unsigned int n_bytes;
            FRESULT wres=f_write(d->fd, (uint8_t *)map, piscsi_u32_write[1],&n_bytes);
            DEBUG("             Bytes written %d\n",n_bytes);
            if(wres!=FR_OK)
            {
               piscsi_request_failed("WRITE f_write", val, wres, d->lba);
               piscsi_error = SCSIERR_ADDRESS;
            }
            else if(n_bytes!=piscsi_u32_write[1])
            {
               printf("SCSI ERROR!!! bytes_to_write=%ld, bytes_written=%d\n",piscsi_u32_write[1],n_bytes);
               piscsi_error = SCSIERR_ADDRESS;
            }
         }
         else
         {
            uint32_t blocks_to_write=piscsi_u32_write[1]/ d->block_size;
            write_disk(d,(uint8_t *)map,blocks_to_write);
         }
      }
      else {
         DEBUG("[PISCSI-%ld] No mapped range found for write.\n", val);
         DEBUG("          Begin data write to disk: 0x%08lX to 0x%08lX\n",piscsi_u32_write[0],piscsi_u32_write[2]);
         if(piscsi_u32_write[1]>=0x180000)
            printf("ERROR SCSI write length>0x180000 (0x%08lX)\n",piscsi_u32_write[1]);
         uint8_t *buffer=(uint8_t *)SCSI_NO_DMA_ADDRESS;
         used_dma = piscsi_u32_write[2];
         if(d->fd>(FIL *)1)
         {
            unsigned int n_bytes;
            FRESULT wres=f_write(d->fd, buffer, piscsi_u32_write[1], &n_bytes);
            DEBUG("             Bytes written %d\n",n_bytes);
            if(wres!=FR_OK)
            {
               piscsi_request_failed("WRITE f_write (bounce)", val, wres, d->lba);
               piscsi_error = SCSIERR_ADDRESS;
            }
            else if(n_bytes!=piscsi_u32_write[1])
            {
               printf("SCSI ERROR!!! bytes_to_write=%ld, bytes_written=%d dma=0x%08lX\n",piscsi_u32_write[1],n_bytes,used_dma);
               piscsi_error = SCSIERR_ADDRESS;
            }
         }
         else
         {
            uint32_t blocks_to_write=piscsi_u32_write[1]/ d->block_size;
            write_disk(d,(uint8_t *)buffer,blocks_to_write);
         }
      }
      Xil_L1DCacheFlush();
      break;
   case PISCSI_CMD_READ_ADDR1:
   case PISCSI_CMD_READ_ADDR2:
   case PISCSI_CMD_READ_ADDR3:
   case PISCSI_CMD_READ_ADDR4: {
      int i = (addr - PISCSI_CMD_READ_ADDR1) / 4;
      piscsi_u32_read[i] = val;
      break;
   }
   case PISCSI_CMD_WRITE_ADDR1:
   case PISCSI_CMD_WRITE_ADDR2:
   case PISCSI_CMD_WRITE_ADDR3:
   case PISCSI_CMD_WRITE_ADDR4: {
      int i = (addr - PISCSI_CMD_WRITE_ADDR1) / 4;
      piscsi_u32_write[i] = val;
      break;
   }
   case PISCSI_CMD_DRVNUM:
      /* NUM_SCSI_UNITS_MAX is 18, so the first index past devs[] is 18, not 17: the old cut >16
       * refused unit 17, which devs[] has room for and BLOCKS17/BLOCKSIZE17 address. */
      if (val >= NUM_SCSI_UNITS_MAX) {
         piscsi_cur_drive = 255;
      }
      else {
         piscsi_cur_drive = val;
      }
      if (piscsi_cur_drive != 255) {
         DEBUG("[PISCSI] (%s) Drive number set to %d (%ld)\n", op_type_names[type], piscsi_cur_drive, val);
      }
      break;
   case PISCSI_CMD_DRVNUMX:
      piscsi_cur_drive = val;
      DEBUG("[PISCSI] DRVNUMX: %ld.\n", val);
      break;
   case PISCSI_CMD_DEBUGME:
      piscsi_debugme(val);
      //            printf("piscsi debugme %ld\n",val);
      break;
   case PISCSI_CMD_DRIVER:
      piscsi_driver_loads++;
      printf("[PISCSI-DRV] DRIVER LOAD #%lu val=%08lX\n", piscsi_driver_loads, val);
      /* Is the boot ROM still the image we loaded? If it is not, the driver we are about to
       * copy into guest RAM is already garbage and no amount of relocating will fix it. */
      piscsi_rom_verify("driver load");
      DEBUG("[PISCSI] Driver copy/patch called, destination address %.8lX.\n", val);
      //            r = 0;//get_mapped_item_by_address(cfg, val);
      if ( ((val>=0x08000000) && (val<0x10000000) && config.cpu_ram)
            ||((val>=0x40000000) && (val<0x50000000) && config.autoconfig_ram)
      )
      {
         /* Same two addresses as in COPYFS: `addr` is this core's view of the copy, `guest_addr` is
            what the guest and the relocated values inside the module must hold. The node pointers
            built below are read by the guest, so they get the guest's address. */
         uint32_t guest_addr = val;
         if(val>=0x40000000) val-=0x20000000;
         //            if (r != -1) {
         uint32_t addr = val;// - cfg->map_offset[r];
         uint8_t *dst_data = 0;//cfg->map_data[r];
         uint8_t cur_partition = 0;
         /* The size of the copy, so the two numbers can be read off one line: the ROM in this
            build is 0x8000 (the driver at 0x1000, the floppy image at 0x3000, both hunks inside
            it), and a copy longer than size - PISCSI_DRIVER_OFFSET writes far past the driver. */
         printf("[PISCSI] driver copied to %08lX: %d B (rom %08lX B, from %04X)\n",
                (unsigned long)guest_addr,
                (int)(piscsi_rom_size - PISCSI_DRIVER_OFFSET),
                (unsigned long)piscsi_rom_size, (unsigned)PISCSI_DRIVER_OFFSET);
         MEMCPY(dst_data + addr, piscsi_rom_ptr + PISCSI_DRIVER_OFFSET, piscsi_rom_size - PISCSI_DRIVER_OFFSET);

#ifdef PISCSI_RESCAN
         /* Before ANYTHING is patched: is the suspicious value already in the copy, and in which
            byte order? This is the question that decides who wrote it, so it has to be answered
            before reloc_hunks() touches a single long. Reported to the diagnostics mailbox
            (z3660_memmap.h +0x800) and printed by the run summary of the port. */
         {
            static int scan_no = 0;
            scan_no++;
            if (scan_no <= 2) {
               volatile uint32_t *dm = (volatile uint32_t *)(uintptr_t)(0x30400000u + 0x800u);
               uint32_t n = piscsi_rom_size - PISCSI_DRIVER_OFFSET;
               uint32_t arm = 0x1C300A6Eu, guest = 0x6E0A301Cu;
               uint32_t n_arm = 0, n_guest = 0, first_arm = 0, first_guest = 0;
               for (uint32_t o = 0; o + 4 <= n; o += 2) {
                  uint32_t v = be32toh(*(uint32_t *)&dst_data[addr + o]);
                  if (v == arm)   { if (!n_arm)   first_arm   = o; n_arm++;   }
                  if (v == guest) { if (!n_guest) first_guest = o; n_guest++; }
               }
               printf("[DIAG:7] driver pass %d @%08lX: copy %u B, ARM-order %08X x%u first@%04X, "
                      "guest-order %08X x%u first@%04X\n",
                      scan_no, (unsigned long)guest_addr, (unsigned)n, (unsigned)arm, (unsigned)n_arm,
                      (unsigned)first_arm, (unsigned)guest, (unsigned)n_guest, (unsigned)first_guest);
               dm[0] = 0x53434131u;                 /* "SCA1" */
               dm[1] = scan_no; dm[2] = n; dm[3] = n_arm; dm[4] = first_arm;
               dm[5] = n_guest; dm[6] = first_guest; dm[7] = guest_addr;
               asm volatile("dsb" ::: "memory");
            }
         }
#endif

         piscsi_hinfo.base_offset = guest_addr;

         reloc_hunks(piscsi_hreloc, dst_data + addr, &piscsi_hinfo, 0);

         /* The BSS hunk is not part of the copied image and the bytes that follow
          * it in the file are its own symbol table, so this region is born
          * dirty. Zero it here or the driver's globals start out as junk. */
         if (piscsi_hinfo.bss_size)
            memset(dst_data + addr + piscsi_hinfo.bss_offset, 0, piscsi_hinfo.bss_size);

#define PUTNODELONG(val) *(uint32_t *)&dst_data[p_offs] = htobe32(val); p_offs += 4;
#define PUTNODELONGBE(val) *(uint32_t *)&dst_data[p_offs] = val; p_offs += 4;

         for (int i = 0; i < 128; i++) {
            rom_partitions[i] = 0;
            rom_partition_prio[i] = 0;
            rom_partition_dostype[i] = 0;
         }
         rom_cur_partition = 0;

         //                uint32_t data_addr = addr + 0x3F00;
         uint32_t data_addr   = addr + BOOT_ROM_SIZE - 0x100;        /* where the string lives */
         uint32_t data_addr_g = guest_addr + BOOT_ROM_SIZE - 0x100;   /* what the node must hold */
         sprintf((char *)dst_data + data_addr, "z3660_scsi.device");
         uint32_t addr2   = addr + BOOT_ROM_SIZE;
         uint32_t addr2_g = guest_addr + BOOT_ROM_SIZE;
         for (int i = 0; i < NUM_SCSI_UNITS_MAX; i++) {
            if (devs[i].fd == 0)
               goto skip_disk;

            if (devs[i].num_partitions) {
               uint32_t p_offs = addr2;
               DEBUG("[PISCSI] Adding %ld partitions for unit %d\n", devs[i].num_partitions, i);
               for (uint32_t j = 0; j < devs[i].num_partitions; j++) {
                  DEBUG("Partition %ld: %s\n", j, devs[i].pb[j]->pb_DriveName + 1);
                  sprintf((char *)dst_data + p_offs, "%s", devs[i].pb[j]->pb_DriveName + 1);
                  devs[i].pb_addres[j]=(uint32_t)(dst_data + p_offs);
                  p_offs += 0x20;
                  PUTNODELONG(addr2_g);// + cfg->map_offset[r]);
                  PUTNODELONG(data_addr_g);// + cfg->map_offset[r]);
                  PUTNODELONG(i);
                  PUTNODELONG(0);
                  uint32_t nodesize = (be32toh(devs[i].pb[j]->pb_Environment[0]) + 1) * 4;
                  MEMCPY(dst_data + p_offs, devs[i].pb[j]->pb_Environment, nodesize);

                  struct pihd_dosnode_data *dat = (struct pihd_dosnode_data *)(&dst_data[addr2+0x20]);

                  if (BE(devs[i].pb[j]->pb_Flags) & 0x01) {
                     DEBUG("Partition is bootable.\n");
                     rom_partition_prio[cur_partition] = BE(dat->priority);
                  }
                  else {
                     DEBUG("Partition is not bootable.\n");
                     rom_partition_prio[cur_partition] = -128;
                  }

                  DEBUG("DOSNode Data:\n");
                  DEBUG("Name: %s Device: %s\n", dst_data + addr2, dst_data + data_addr);
                  DEBUG("Unit: %ld Flags: %ld Pad1: %ld\n", BE(dat->unit), BE(dat->flags), BE(dat->pad1));
                  DEBUG("Node len: %ld Block len: %ld\n", BE(dat->node_len) * 4, BE(dat->block_len) * 4);
                  DEBUG("H: %ld SPB: %ld BPS: %ld\n", BE(dat->surf), BE(dat->secs_per_block), BE(dat->blocks_per_track));
                  DEBUG("Reserved: %ld Prealloc: %ld\n", BE(dat->reserved_blocks), BE(dat->pad2));
                  DEBUG("Interleaved: %ld Buffers: %ld Memtype: %ld\n", BE(dat->interleave), BE(dat->buffers), BE(dat->mem_type));
                  DEBUG("Lowcyl: %ld Highcyl: %ld Prio: %ld\n", BE(dat->lowcyl), BE(dat->highcyl), BE(dat->priority));
                  DEBUG("Maxtransfer: %.8lX Mask: %.8lX\n", BE(dat->maxtransfer), BE(dat->transfer_mask));
                  DEBUG("DOSType: %.8lX\n", BE(dat->dostype));

                  rom_partitions[cur_partition] = addr2_g + 0x20;// + cfg->map_offset[r];
                  rom_partition_dostype[cur_partition] = dat->dostype;
                  cur_partition++;
                  addr2 += 0x100;
                  addr2_g += 0x100;
                  p_offs = addr2;
               }
            }
            skip_disk:;
         }
         Xil_L1DCacheFlush();
         Xil_L2CacheFlush();
         /* Publish what just landed in guest RAM. This is not disk data: it is code and relocated
          * pointers, and the guest reads them through the *other* core's cache, which still holds
          * the previous contents - and keeps blocks compiled from the old code. Core 1 drops both,
          * but the length only exists here. `addr` is the DDR view: that is what has to be
          * invalidated, not the guest's address. */
         shared->scsi_copy_addr = addr;
         shared->scsi_copy_len  = piscsi_rom_size - PISCSI_DRIVER_OFFSET;
         dsb();
         shared->scsi_copy_seq++;
      }
      else
      {
         printf("[PISCSI] DRIVER Address 0x%08lX not mapped in FPGA RAM...\n",val);
      }

      break;
   case PISCSI_CMD_NEXTPART:
      DEBUG("[PISCSI] Switch partition %ld -> %ld\n", rom_cur_partition, rom_cur_partition + 1);
      rom_cur_partition++;
      break;
   case PISCSI_CMD_NEXTFS:
      DEBUG("[PISCSI] Switch file system %ld -> %ld\n", rom_cur_fs, rom_cur_fs + 1);
      rom_cur_fs++;
      break;
   case PISCSI_CMD_COPYFS: {
      uint32_t addr=val;
      if ( ((addr>=0x08000000) && (addr<0x10000000) && config.cpu_ram)
            ||((addr>=0x40000000) && (addr<0x50000000) && config.autoconfig_ram)
      )
      {
         /* Two addresses, and they are not the same thing:
              - `addr` is where the bytes live for this core (the DDR view),
              - `guest_addr` is what the guest's structures and the relocated pointers *inside* the
                module have to hold.
            They only differ when the guest's buffer lands in its Z3 window (0x40000000..0x50000000).
            reloc_hunk() computes every patched value as `src + base_offset + rel`, so handing it the
            DDR view makes the whole module point at core0's addresses: a handler copied that way
            faults the moment it touches its own data (measured: 0x2F3C8004 = handler base + 4). */
         uint32_t guest_addr = addr;
         if(addr>=0x40000000) addr-=0x20000000;
         printf("[PISCSI] Copy file system %ld to %.8lX and reloc.\n", rom_cur_fs + 1, addr);
         piscsi_rom_verify("copyfs");
         //            r = 0;//get_mapped_item_by_address(cfg, addr);
         //            if (r != -1) {
         MEMCPY((uint8_t *)addr, filesystems[rom_cur_fs].binary_data, filesystems[rom_cur_fs].h_info.byte_size);

#ifdef PISCSI_RESCAN
         /* Same question as for the driver, and the other candidate: this is what the guest's
            filesystem handler runs from. Looks for the two byte orders of the address the exec
            walk chokes on (0x6E0A301C seen by the guest, 0x1C300A6E as the ARM would hold it)
            BEFORE reloc_hunks() touches anything, plus the RTG base itself, which would mean a
            pointer built against core0's DDR view. Prints only when it finds something. */
         {
            uint32_t n = filesystems[rom_cur_fs].h_info.byte_size;
            uint32_t pat[] = { 0x6E0A301Cu, 0x1C300A6Eu, 0x18000000u, 0x04300A6Eu };
            const char *nm[] = { "guest-order", "arm-order", "rtg-base", "rtg-off" };
            for (uint32_t k = 0; k < 4; k++) {
               uint32_t cnt = 0, first = 0;
               for (uint32_t o = 0; o + 4 <= n; o += 2) {
                  if (be32toh(*(uint32_t *)&((uint8_t *)addr)[o]) == pat[k]) {
                     if (!cnt) first = o;
                     cnt++;
                  }
               }
               if (cnt)
                  printf("[DIAG:8] fs %ld %s %08lX x%u first@%04X\n",
                         rom_cur_fs + 1, nm[k], (unsigned long)pat[k], (unsigned)cnt, (unsigned)first);
            }
            {
               volatile uint32_t *dm = (volatile uint32_t *)(uintptr_t)(0x30400000u + 0x800u);
               dm[8] = rom_cur_fs + 1;
               dm[9] = n;
               dm[10] = be32toh(*(uint32_t *)&((uint8_t *)addr)[0]);
               dm[11] = be32toh(*(uint32_t *)&((uint8_t *)addr)[4]);
               asm volatile("dsb" ::: "memory");
            }
         }
#endif

         /* The BSS is not part of the copied bytes: the module's own globals live there, and the
            buffer it lands in is guest memory that may well be dirty (the previous tenant of that
            RAM, or simply uninitialised). Leaving it as it was is what makes a filesystem walk
            impossible pointers - measured as bus errors in Zorro III space
            (0x6E0A301C / 0x6E0A3004) right after the copies. The driver and floppy copies have
            always zeroed theirs; the file systems did not. */
         if (filesystems[rom_cur_fs].h_info.bss_size)
            memset((uint8_t *)addr + filesystems[rom_cur_fs].h_info.bss_offset, 0,
                   filesystems[rom_cur_fs].h_info.bss_size);
         filesystems[rom_cur_fs].h_info.base_offset = guest_addr;
         printf("[PISCSI] Relocating file system %ld with base offset %.8lX\n", rom_cur_fs + 1, filesystems[rom_cur_fs].h_info.base_offset);
         reloc_hunks(filesystems[rom_cur_fs].relocs, (uint8_t*) addr, &filesystems[rom_cur_fs].h_info, 0);
         filesystems[rom_cur_fs].handler = guest_addr;
         printf("[PISCSI] Flushing caches after copying file system %ld.\n", rom_cur_fs + 1);
         Xil_L1DCacheFlush();
//         Xil_L2CacheFlush();
         /* Same as the driver copy: code plus relocated pointers, and core 1 is holding the old
          * contents of this memory (and blocks compiled from it). The BSS is zeroed here too, so it
          * belongs to the same range. */
         shared->scsi_copy_addr = addr;
         shared->scsi_copy_len  = filesystems[rom_cur_fs].h_info.byte_size +
                                  filesystems[rom_cur_fs].h_info.bss_size;
         dsb();
         shared->scsi_copy_seq++;
         //            }
      }
      else
      {
         printf("[PISCSI] COPYFS Address 0x%08lX not mapped in FPGA RAM...\n",addr);
      }
   }
   break;
   case PISCSI_CMD_SETFSH: {
      int i = 0;
      DEBUG("[PISCSI] Set handler for partition %ld (DeviceNode: %.8lX)\n", rom_cur_partition, val);
      uint32_t addr = val;// - cfg->map_offset[r];
      if ( ((addr>=0x08000000) && (addr<0x10000000) && config.cpu_ram)
         ||((addr>=0x40000000) && (addr<0x50000000) && config.autoconfig_ram)
      )
      {
         if(addr>=0x40000000) addr-=0x20000000;
         struct DeviceNode *node = (struct DeviceNode *)(/*cfg->map_data[r] +*/ addr);
         char *dosID = (char *)&rom_partition_dostype[rom_cur_partition];

         DEBUG("[PISCSI] Partition DOSType is %c%c%c/%d\n", dosID[0], dosID[1], dosID[2], dosID[3]);
         for (i = 0; i < piscsi_num_fs; i++) {
            if (rom_partition_dostype[rom_cur_partition] == filesystems[i].FS_ID) {
               node->dn_SegList = htobe32((((filesystems[i].handler) + filesystems[i].h_info.header_size) >> 2));
               node->dn_GlobalVec = 0xFFFFFFFF;
               goto fs_found;
            }
         }
         node->dn_GlobalVec = 0xFFFFFFFF;
         node->dn_SegList = 0;
         printf("[!!!PISCSI] Found no handler for file system %c%c%c/%d\n", dosID[0], dosID[1], dosID[2], dosID[3]);
         Xil_L1DCacheFlush();
         Xil_L2CacheFlush();
         break;
         fs_found:;
         DEBUG("[FS-HANDLER] Next: %ld Type: %.8lX\n", BE(node->dn_Next), BE(node->dn_Type));
         DEBUG("[FS-HANDLER] Task: %ld Lock: %ld\n", BE(node->dn_Task), BE(node->dn_Lock));
         DEBUG("[FS-HANDLER] Handler: %ld Stacksize: %ld\n", BE((uint32_t)node->dn_Handler), BE(node->dn_StackSize));
         DEBUG("[FS-HANDLER] Priority: %ld Startup: %ld (%.8lX)\n", BE((uint32_t)node->dn_Priority), BE(node->dn_Startup), BE(node->dn_Startup));
         DEBUG("[FS-HANDLER] SegList: %.8lX GlobalVec: %ld\n", BE((uint32_t)node->dn_SegList), BE(node->dn_GlobalVec));
         DEBUG("[PISCSI] Handler for partition %.8lX set to %.8lX (%.8lX).\n", BE((uint32_t)node->dn_Name), filesystems[i].FS_ID, filesystems[i].handler);
         Xil_L1DCacheFlush();
         Xil_L2CacheFlush();
      }
      else
      {
         printf("[PISCSI] SETFSH Address 0x%08lX not mapped in FPGA RAM...\n",val);
      }
      break;
   }
   case PISCSI_CMD_LOADFS: {
      DEBUG("[PISCSI] Attempt to load file system for partition %ld from disk.\n", rom_cur_partition);
      printf("->>>>>>>>>>>>>>>>>>> a1 %08lX\n",val);
      printf("[PISCSI-DUMP] LOADFS partition=%lu cur_fs=%lu num_fs=%u val=%08lX\n", rom_cur_partition, rom_cur_fs, piscsi_num_fs, val);
      { int __pi; for(__pi=0;__pi<8;__pi++) printf("[PISCSI-DUMP] part[%d]=%08lX dostype=%08lX prio=%ld\n", __pi, rom_partitions[__pi], rom_partition_dostype[__pi], rom_partition_prio[__pi]); }
      uint32_t addr = val;
      if ( ((addr>=0x08000000) && (addr<0x10000000) && config.cpu_ram)
         ||((addr>=0x40000000) && (addr<0x50000000) && config.autoconfig_ram)
      )
      {
         if(addr>=0x40000000) addr-=0x20000000;
         char *dosID = (char *)&rom_partition_dostype[rom_cur_partition];
         filesystems[piscsi_num_fs].binary_data = NULL;
         filesystems[piscsi_num_fs].fhb = NULL;
         filesystems[piscsi_num_fs].FS_ID = rom_partition_dostype[rom_cur_partition];
         filesystems[piscsi_num_fs].handler = 0;
         if (load_fs(&filesystems[piscsi_num_fs], dosID) != -1) {
            printf("[FSHD-Late] Loaded file system %c%c%c/%d from fs storage.\n", dosID[0], dosID[1], dosID[2], dosID[3]);
            piscsi_u32_read[3] = piscsi_num_fs;
            rom_cur_fs = piscsi_num_fs;
            piscsi_num_fs++;
         } else {
            printf("[FSHD-Late] Failed to load file system %c%c%c/%d from fs storage.\n", dosID[0], dosID[1], dosID[2], dosID[3]);
            piscsi_u32_read[3] = 0xFFFFFFFF;
         }
      }
      else
      {
         printf("[PISCSI] LOADFS Address 0x%08lX not mapped in FPGA RAM...\n",val);
      }
      Xil_L1DCacheFlush();
      Xil_L2CacheFlush();
   break;
   }
   case PISCSI_DBG_VAL1:
   case PISCSI_DBG_VAL2:
   case PISCSI_DBG_VAL3:
   case PISCSI_DBG_VAL4:
   case PISCSI_DBG_VAL5:
   case PISCSI_DBG_VAL6:
   case PISCSI_DBG_VAL7:
   case PISCSI_DBG_VAL8: {
      int i = (addr - PISCSI_DBG_VAL1) / 4;
      piscsi_dbg[i] = val;
      break;
   }
   case PISCSI_DBG_MSG:
      print_piscsi_debug_message(val);
      break;
   case PISCSI_CMD_EXPBASE: {
      if(val>=0x08000000 && val<0x10000000)
      {
         char *str=(char*)val+1;
         char drivename[20];
         unsigned int i;
         for(i=0;i<strlen(str);i++)
         {
            drivename[i]=str[i];
            if(drivename[i]>='a' && drivename[i]<='z')
               drivename[i]+='A'-'a';
         }
         drivename[i]=0;
         printf("%s 0x%08lX\n",drivename,val);
         for(int k=0;k<NUM_SCSI_UNITS_MAX;k++)
         {
            PISCSI_DEV *d = &devs[k];
            for (unsigned int i = 0; i < d->num_partitions; i++) {
               char tempname[20];
               strcpy(tempname,(char *)(d->pb[i]->pb_DriveName + 1));
               unsigned int j;
               for(j=0;j<strlen(tempname);j++)
               {
                  if(tempname[j]>='a' && tempname[j]<='z')
                     tempname[j]+='A'-'a';
               }
               if (strcmp(drivename, tempname) == 0) {
                  if(tempname[strlen(tempname)-3]=='.')
                  {
                     int current=tempname[strlen(tempname)-1]-'0';
                     current+=(tempname[strlen(tempname)-2]-'0')*10;
                     tempname[strlen(tempname)-3]=0;
                     printf("[PISCSI] Duplicate partition name %s. Temporarily renaming to %s.%d\n", d->pb[i]->pb_DriveName + 1, tempname, current + 1);
                     current++;
                     sprintf((char *)d->pb[i]->pb_DriveName + 1 + d->pb[i]->pb_DriveName[0]-2, ".%d", current);
                     if (current > 99)
                        d->pb[i]->pb_DriveName[0]++;
                     sprintf((char *)d->pb_addres[i], "%s", d->pb[i]->pb_DriveName + 1);
                  }
                  else if(tempname[strlen(tempname)-2]=='.')
                  {
                     int current=tempname[strlen(tempname)-1]-'0';
                     tempname[strlen(tempname)-2]=0;
                     printf("[PISCSI] Duplicate partition name %s. Temporarily renaming to %s.%d\n", d->pb[i]->pb_DriveName + 1, tempname, current + 1);
                     current++;
                     sprintf((char *)d->pb[i]->pb_DriveName + 1 + d->pb[i]->pb_DriveName[0]-2, ".%d", current);
                     if (current > 9)
                        d->pb[i]->pb_DriveName[0]++;
                     sprintf((char *)d->pb_addres[i], "%s", d->pb[i]->pb_DriveName + 1);
                  }
                  else
                  {
                     printf("[PISCSI] Duplicate partition name %s. Temporarily renaming to %s.%d\n", d->pb[i]->pb_DriveName + 1, d->pb[i]->pb_DriveName + 1, 1);
                     sprintf((char *)d->pb[i]->pb_DriveName + 1 + d->pb[i]->pb_DriveName[0], ".%d", 1);
                     d->pb[i]->pb_DriveName[0] += 2;
                     sprintf((char *)d->pb_addres[i], "%s", d->pb[i]->pb_DriveName + 1);
                  }
                  goto partition_renamed2;
               }
            }
         }
      }
      else
      {
         printf("[PISCSI] Error Mountlist device at 0x%08lX !!!\n",val);
      }
      partition_renamed2:
      break;
   }
   case PISCSI_CMD_BLOCKS:
      printf("[!!!PISCSI] WARN: Write to read only register PISCSI_CMD_BLOCKS (%.8lX: %ld)\n", addr, val);
      break;
   default:
      //            DEBUG("[!!!PISCSI] WARN: Unhandled %s register write to %.8lX: %ld\n", op_type_names[type], addr, val);
      printf("[!!!PISCSI] WARN: Unhandled register write to %.8lX: %ld\n", addr, val);
      break;
   }
   ACTIVITY_LED_OFF; // OFF
}

#define PIB 0x00

/* Block count for a unit, as reported by the BLOCKS / BLOCKS0+4n / BLOCKS10+4n
 * registers.
 *
 * block_size can be 0 here. An UNMAPPED unit has block_size 0 (devs[] is BSS,
 * only piscsi_map_drive() assigns it, piscsi_shutdown() zeroes it again), and the
 * guest's boot bus scan reads BLOCKS0+4n for every unit before it knows which ones
 * are attached. A MAPPED unit gets block_size 0 from an RDB whose rdb_BlockBytes
 * is 0, since piscsi_parse_rdb() copies the field unchecked. The Cortex-A9 has no
 * integer divide, so `fs / block_size` goes to libgcc's __aeabi_uldivmod, which
 * does not trap on a zero divisor: it returns 0 for 0/0 (the unmapped case comes
 * out right by luck) and all ones for n/0, so the unit reports 4294967295 blocks.
 *
 * Report 0 blocks instead, the answer the guest already reads as "no drive". */
static uint32_t piscsi_unit_blocks(uint8_t unit)
{
   if (unit >= NUM_SCSI_UNITS_MAX)
      return 0;
   PISCSI_DEV *d = &devs[unit];
   if (d->block_size == 0)
      return 0;
   return (uint32_t)(d->fs / d->block_size);
}

uint32_t handle_piscsi_read(uint32_t addr, uint8_t type) {
   ACTIVITY_LED_ON; // ON
//   printf("[PISCSI-TRACE] SEQ=%lu rcmd=0x%03lX type=%d\n", ++piscsi_seq, addr, type);
   if (type) {}

   if (addr >= PISCSI_CMD_ROM) {
      uint32_t romoffs = addr - PISCSI_CMD_ROM;
      if (romoffs < (piscsi_rom_size + PIB)) {
         //            DEBUG("[PISCSI] %s read from Boot ROM @$%.4X (%.8X): ", op_type_names[type], romoffs, addr);
         uint32_t v = 0;
         switch (type) {
         case OP_TYPE_BYTE:
            v = piscsi_rom_ptr[romoffs - PIB];
            //                    DEBUG("%.2X\n", v);
            //                    printf("[PISCSI] Read from Boot ROM @$%.4lX (%.8lX): 0x%02lX\n", romoffs, addr, v);
            break;
         case OP_TYPE_WORD:
            v = be16toh(*((uint16_t *)(piscsi_rom_ptr + romoffs - PIB)));
            //                    DEBUG("%.4X\n", v);
            //                    printf("[PISCSI] Read from Boot ROM @$%.4lX (%.8lX): 0x%04lX\n", romoffs, addr, v);
            break;
         case OP_TYPE_LONGWORD:
            v = be32toh(*((uint32_t *)(piscsi_rom_ptr + romoffs - PIB)));
            //                    DEBUG("%.8X\n", v);
            //                    printf("[PISCSI] Read from Boot ROM @$%.4lX (%.8lX): 0x%08lX\n", romoffs, addr, v);
            break;
         }
         /* No cache maintenance here, and this is not an oversight.
          *
          * The guest runs this ROM, so it is read one instruction at a time: flushing the 16 KB
          * range out of L1 and L2 on every single read put a ~290 us tax on every access, and the
          * access is nothing but a byte fetch. Measured on the board: HANDLER scsi avg 294 us with
          * 1926 of 2000 calls over 100 us, and the main loop held at 3400 iterations/s while the
          * ROM was being executed, against 1.28M once it is not. The data path was never the
          * problem: disk reads move 10-15 MB/s through the same handler.
          *
          * Nothing here needs it. The image is written once and flushed once (whole L1 and L2) at
          * the end of piscsi_init, and what leaves this function is a register value, not a pointer
          * the guest will dereference. */
         ACTIVITY_LED_OFF; // OFF
         return v;
      }
      ACTIVITY_LED_OFF; // OFF
      return 0;
   }

   /* Every register below that answers from devs[] does it through piscsi_cur_drive, and a DRVNUM
    * write of a unit number above the array leaves that at 255 as the "no unit" marker (see the
    * DRVNUM case below). devs[255] on an 18-entry array is not something the compiler can catch and
    * not a fault the ARM raises - it is 238 structures past the end, so the guest gets whatever
    * bytes happen to be there:
    *   [PISCSI] LONGWORD Read from CYLS  255: -11842741
    *   [PISCSI] LONGWORD Read from HEADS 255: 19276
    *   [PISCSI] LONGWORD Read from SECS  255: 65355
    * and DRVTYPE answered "drive attached" out of the same bytes, which is the worse half: it told
    * the guest there is a disk on a unit that does not exist. piscsi_unit_ok() guards the data
    * path; this guards the register path. */
   const int unit_present = piscsi_cur_drive < NUM_SCSI_UNITS_MAX;
   const uint32_t no_unit = 0;

   switch (addr) {
   case PISCSI_CMD_READ_ADDR1:
   case PISCSI_CMD_READ_ADDR2:
   case PISCSI_CMD_READ_ADDR3:
   case PISCSI_CMD_READ_ADDR4: {
      int i = (addr - PISCSI_CMD_READ_ADDR1) / 4;
      ACTIVITY_LED_OFF; // OFF
      return piscsi_u32_read[i];
      break;
   }
   case PISCSI_CMD_WRITE_ADDR1:
   case PISCSI_CMD_WRITE_ADDR2:
   case PISCSI_CMD_WRITE_ADDR3:
   case PISCSI_CMD_WRITE_ADDR4: {
      int i = (addr - PISCSI_CMD_WRITE_ADDR1) / 4;
      ACTIVITY_LED_OFF; // OFF
      return piscsi_u32_write[i];
      break;
   }
   case PISCSI_CMD_DRVTYPE:
      if (!unit_present) {
         ACTIVITY_LED_OFF; // OFF
         return no_unit;
      }
      if (devs[piscsi_cur_drive].fd == 0) {
         DEBUG("[PISCSI] %s Read from DRVTYPE %d, drive not attached.\n", op_type_names[type], piscsi_cur_drive);
         ACTIVITY_LED_OFF; // OFF
         return 0;
      }
      DEBUG("[PISCSI] %s Read from DRVTYPE %d, drive attached.\n", op_type_names[type], piscsi_cur_drive);
      ACTIVITY_LED_OFF; // OFF
      return 1;
      break;
   case PISCSI_CMD_PDT:
      if (!unit_present) {
         ACTIVITY_LED_OFF; // OFF
         return no_unit;
      }
      DEBUG("[PISCSI] %s Read from PDT %d: 0x%02X\n", op_type_names[type], piscsi_cur_drive, devs[piscsi_cur_drive].pdt);
      ACTIVITY_LED_OFF; // OFF
      return devs[piscsi_cur_drive].pdt;
      break;
   case PISCSI_CMD_STATUS: {
      uint32_t status = piscsi_error;
      piscsi_error = 0;
      DEBUG("[PISCSI] %s Read from STATUS: 0x%02lX\n", op_type_names[type], status);
      ACTIVITY_LED_OFF; // OFF
      return status;
      break;
   }
   case PISCSI_CMD_DRVNUM:
      ACTIVITY_LED_OFF; // OFF
      return piscsi_cur_drive;
      break;
   case PISCSI_CMD_CYLS:
      if (!unit_present) {
         ACTIVITY_LED_OFF; // OFF
         return no_unit;
      }
      DEBUG("[PISCSI] %s Read from CYLS %d: %ld\n", op_type_names[type], piscsi_cur_drive, devs[piscsi_cur_drive].c);
      ACTIVITY_LED_OFF; // OFF
      return devs[piscsi_cur_drive].c;
      break;
   case PISCSI_CMD_HEADS:
      if (!unit_present) {
         ACTIVITY_LED_OFF; // OFF
         return no_unit;
      }
      DEBUG("[PISCSI] %s Read from HEADS %d: %d\n", op_type_names[type], piscsi_cur_drive, devs[piscsi_cur_drive].h);
      ACTIVITY_LED_OFF; // OFF
      return devs[piscsi_cur_drive].h;
      break;
   case PISCSI_CMD_SECS:
      if (!unit_present) {
         ACTIVITY_LED_OFF; // OFF
         return no_unit;
      }
      DEBUG("[PISCSI] %s Read from SECS %d: %d\n", op_type_names[type], piscsi_cur_drive, devs[piscsi_cur_drive].s);
      ACTIVITY_LED_OFF; // OFF
      return devs[piscsi_cur_drive].s;
      break;
   case PISCSI_CMD_BLOCKS: {
      if (!unit_present) {
         ACTIVITY_LED_OFF; // OFF
         return no_unit;
      }
      uint32_t blox = piscsi_unit_blocks(piscsi_cur_drive);   // 0 if the unit is unmapped
      DEBUG("[PISCSI] %s Read from BLOCKS [drive %d]: %ld\n", op_type_names[type], piscsi_cur_drive, blox);
      DEBUG("filesize: %lld (%lld blocks*block_size)\n", devs[piscsi_cur_drive].fs, ((FSIZE_t)blox)*devs[piscsi_cur_drive].block_size);
      ACTIVITY_LED_OFF; // OFF
      return blox;
      break;
   }

   case PISCSI_CMD_BLOCKS0:
   case PISCSI_CMD_BLOCKS1:
   case PISCSI_CMD_BLOCKS2:
   case PISCSI_CMD_BLOCKS3:
   case PISCSI_CMD_BLOCKS4:
   case PISCSI_CMD_BLOCKS5:
   case PISCSI_CMD_BLOCKS6:
   case PISCSI_CMD_BLOCKS7: {
      piscsi_cur_drive=(addr-PISCSI_CMD_BLOCKS0) / 4;
      /* The boot bus scan reads this for every unit, mapped or not -- see
       * piscsi_unit_blocks(): an unmapped unit has block_size 0. */
      uint32_t blox = piscsi_unit_blocks(piscsi_cur_drive);
      DEBUG("[PISCSI] %s Read from BLOCKS [drive %d]: %ld\n", op_type_names[type], piscsi_cur_drive, blox);
      DEBUG("filesize: %lld (%lld blocks*block_size)\n", devs[piscsi_cur_drive].fs, ((FSIZE_t)blox)*devs[piscsi_cur_drive].block_size);
      ACTIVITY_LED_OFF; // OFF
      return blox;
   }

   case PISCSI_CMD_BLOCKS10:
   case PISCSI_CMD_BLOCKS11:
   case PISCSI_CMD_BLOCKS12:
   case PISCSI_CMD_BLOCKS13:
   case PISCSI_CMD_BLOCKS14:
   case PISCSI_CMD_BLOCKS15:
   case PISCSI_CMD_BLOCKS16:
   case PISCSI_CMD_BLOCKS17: {
      piscsi_cur_drive=10+(addr-PISCSI_CMD_BLOCKS10) / 4;
      /* Same divisor guard as the BLOCKS0+4n group; the SD-partition units are
       * unmapped unless mount_sd_0x76 / mount_sd_root is set. */
      uint32_t blox = piscsi_unit_blocks(piscsi_cur_drive);
      DEBUG("[PISCSI] %s Read from BLOCKS [drive %d]: %ld\n", op_type_names[type], piscsi_cur_drive, blox);
      DEBUG("filesize: %lld (%lld blocks*block_size)\n", devs[piscsi_cur_drive].fs, ((FSIZE_t)blox)*devs[piscsi_cur_drive].block_size);
      ACTIVITY_LED_OFF; // OFF
      return blox;
   }
   case PISCSI_CMD_GETPART: {
      DEBUG("[PISCSI] Get ROM partition %ld offset: %.8lX\n", rom_cur_partition, rom_partitions[rom_cur_partition]);
      ACTIVITY_LED_OFF; // OFF
      return rom_partitions[rom_cur_partition];
      break;
   }
   case PISCSI_CMD_GETPRIO:
      DEBUG("[PISCSI] Get partition %ld boot priority: %ld\n", rom_cur_partition, rom_partition_prio[rom_cur_partition]);
      ACTIVITY_LED_OFF; // OFF
      return rom_partition_prio[rom_cur_partition];
      break;
   case PISCSI_CMD_GETFS:
      DEBUG("[PISCSI] Get current loaded file system: %.8lX\n", filesystems[rom_cur_fs].FS_ID);
      ACTIVITY_LED_OFF; // OFF
      return filesystems[rom_cur_fs].FS_ID;
   case PISCSI_CMD_FSSIZE:
      DEBUG("[PISCSI] Get alloc size of loaded file system: %ld\n", filesystems[rom_cur_fs].h_info.alloc_size);
      ACTIVITY_LED_OFF; // OFF
      return filesystems[rom_cur_fs].h_info.alloc_size;
   case PISCSI_CMD_BLOCKSIZE:
      if (!unit_present) {
         ACTIVITY_LED_OFF; // OFF
         return no_unit;
      }
      DEBUG("[PISCSI] Get block size of drive %d: %ld\n", piscsi_cur_drive, devs[piscsi_cur_drive].block_size);
      ACTIVITY_LED_OFF; // OFF
      return devs[piscsi_cur_drive].block_size;
   case PISCSI_CMD_BLOCKSIZE0:
   case PISCSI_CMD_BLOCKSIZE1:
   case PISCSI_CMD_BLOCKSIZE2:
   case PISCSI_CMD_BLOCKSIZE3:
   case PISCSI_CMD_BLOCKSIZE4:
   case PISCSI_CMD_BLOCKSIZE5:
   case PISCSI_CMD_BLOCKSIZE6:
   case PISCSI_CMD_BLOCKSIZE7:
      piscsi_cur_drive=(addr-PISCSI_CMD_BLOCKSIZE0) / 4;
      DEBUG("[PISCSI] Get block size of drive %d: %ld\n", piscsi_cur_drive, devs[piscsi_cur_drive].block_size);
      ACTIVITY_LED_OFF; // OFF
      return devs[piscsi_cur_drive].block_size;
   case PISCSI_CMD_BLOCKSIZE10:
   case PISCSI_CMD_BLOCKSIZE11:
   case PISCSI_CMD_BLOCKSIZE12:
   case PISCSI_CMD_BLOCKSIZE13:
   case PISCSI_CMD_BLOCKSIZE14:
   case PISCSI_CMD_BLOCKSIZE15:
   case PISCSI_CMD_BLOCKSIZE16:
   case PISCSI_CMD_BLOCKSIZE17:
      piscsi_cur_drive=10+(addr-PISCSI_CMD_BLOCKSIZE10) / 4;
      DEBUG("[PISCSI] Get block size of drive %d: %ld\n", piscsi_cur_drive, devs[piscsi_cur_drive].block_size);
      ACTIVITY_LED_OFF; // OFF
      return devs[piscsi_cur_drive].block_size;
   case PISCSI_CMD_GET_FS_INFO: {
      int i = 0;
      printf("[PISCSI-CHK] GET_FS_INFO cur_partition=%lu dostype=%08lX num_fs=%u\n", rom_cur_partition, rom_partition_dostype[rom_cur_partition], piscsi_num_fs);
      //            uint32_t val = piscsi_u32[1];
      int32_t r = 0;//get_mapped_item_by_address(cfg, val);
      if (r != -1) {
#ifdef PISCSI_DEBUG
         //                uint32_t addr = val;// - cfg->map_offset[r];
         char *dosID = (char *)&rom_partition_dostype[rom_cur_partition];
         DEBUG("[PISCSI-GET-FS-INFO] Partition DOSType is %c%c%c/%d\n", dosID[0], dosID[1], dosID[2], dosID[3]);
#endif
         for (i = 0; i < piscsi_num_fs; i++) {
            if (rom_partition_dostype[rom_cur_partition] == filesystems[i].FS_ID) {
               ACTIVITY_LED_OFF; // OFF
               return 0;
            }
         }
      }
      ACTIVITY_LED_OFF; // OFF
      return 1;
   }
   case PISCSI_CMD_USED_DMA: {
      ACTIVITY_LED_OFF; // OFF
      uint32_t temp=used_dma;
      //           DEBUG("Read used_dma=%08lX\n",used_dma);
      used_dma=0;
      return(temp);
   }
   default:
      DEBUG("[!!!PISCSI] WARN: Unhandled %s register read from %.8lX\n", op_type_names[type], addr);
      break;
   }

   ACTIVITY_LED_OFF; // OFF
   return 0;
}
