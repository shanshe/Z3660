#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "cpu_emulator.h"
#include "hunk-reloc.h"
#include "xpseudo_asm_gcc.h"
#include "z3660_scsi_enums.h"
#include "scsi.h"
#include <ff.h>
#include <diskio.h>

#ifdef FAKESTORM
#define lseek64 lseek
#endif

#define DEBUG2 if(debug) printf
/* Per-offset detail: ~200 lines per driver load that bury everything else
 * useful in the log. Kept, but one level up: pass debug > 1 to see it. */
#define DEBUG3 if(debug > 1) printf

#define DEBUG_SPAMMY(...)
#define DEBUG(...)
#define DEBUGME(...)
//#define DEBUGME printf
//#define DEBUG_SPAMMY printf
//#define DEBUG printf

#define BE(val) be32toh(val)
#define BE16(val) be16toh(val)

#define READLW(a, b) f_read(b, &a, 4, &n_bytes); a = be32toh(a);
#define READW(a, b) f_read(b, &a, 2, &n_bytes); a = be16toh(a);

uint32_t lw = 0;
static uint32_t file_offset = 0, add_size = 0;

char *hunk_id_name(uint32_t index) {
   switch (index) {
   case HUNKTYPE_HEADER:
      return "HUNK_HEADER";
   case HUNKTYPE_CODE:
      return "HUNK_CODE";
   case HUNKTYPE_HUNK_RELOC32:
      return "HUNK_RELOC32";
   case HUNKTYPE_SYMBOL:
      return "HUNK_SYMBOL";
   case HUNKTYPE_BSS:
      return "HUNK_BSS";
   case HUNKTYPE_DATA:
      return "HUNK_DATA";
   case HUNKTYPE_END:
      return "HUNK_END";
   default:
      return "UNKNOWN HUNK TYPE";
   }
}

/* Make sure hunk_offsets[] (and hunk_sizes[], when it exists) can hold index+1 entries.
 *
 * WHY THIS IS NEEDED: num_hunks was only ever set by HUNKTYPE_HEADER. An AmigaOS filesystem
 * handler is not a loadable executable - it is a resource with HUNK_CODE / HUNK_DATA hunks and
 * no HUNK_HEADER at all - so num_hunks stayed at whatever malloc left there (0, or 1), the
 * arrays below were allocated with that size, and every hunk after the first was written PAST
 * the end of both: the heap of core0 got trashed, and reloc_hunk() then read hunk_offsets[target]
 * out of memory it did not own. That is where the impossible pointers came from - the same one
 * on every boot, since the heap layout only depends on build order (0x6E0A301C, then 0x67502E04
 * with d1=0x67502F02 used as an address by "lea (a0,d1*4); move.l (a0),d1").
 *
 * Growth is by doubling from 8 entries and the old contents are copied over, so the offsets
 * already handed out stay valid. There is no realloc() in this firmware; malloc+memcpy+free is
 * used instead. */
static int hunk_grow(HUNK_INFO *info, uint32_t need) {
   if (need <= info->alloc_hunks)
      return 0;

   uint32_t n = info->alloc_hunks ? info->alloc_hunks : 8u;
   while (n < need)
      n *= 2u;

   uint32_t *offs = malloc(n * sizeof(uint32_t));
   if (!offs)
      return -1;
   uint32_t *szs = NULL;
   if (info->hunk_sizes) {
      szs = malloc(n * sizeof(uint32_t));
      if (!szs) {
         free(offs);
         return -1;
      }
   }
   for (uint32_t i = 0; i < info->alloc_hunks; i++) {
      offs[i] = info->hunk_offsets[i];
      if (szs)
         szs[i] = info->hunk_sizes[i];
   }
   for (uint32_t i = info->alloc_hunks; i < n; i++) {      /* never trust what malloc returns */
      offs[i] = 0;
      if (szs)
         szs[i] = 0;
   }
   free(info->hunk_offsets);
   info->hunk_offsets = offs;
   if (szs) {
      free(info->hunk_sizes);
      info->hunk_sizes = szs;
   }
   info->alloc_hunks = n;
   return 0;
}

int process_hunk(uint32_t index, HUNK_INFO *info, FIL *f, HUNK_RELOC *hreloc, int debug) {
   if (!f)
      return -1;

   uint32_t discard = 0, cur_hunk = 0, offs32 = 0;
   unsigned int n_bytes;
   switch (index) {
   case HUNKTYPE_HEADER:
      DEBUG2("[HUNK_RELOC] Processing hunk HEADER.\n");
      do {
         READLW(discard, f);
         if (discard) {
            if (info->libnames[info->num_libs]) {
               free(info->libnames[info->num_libs]);
               info->libnames[info->num_libs] = NULL;
            }
            info->libnames[info->num_libs] = malloc(discard * 4);
            f_read(f,info->libnames[info->num_libs], discard * 4, &n_bytes);
            info->num_libs++;
         }
      } while (discard && !f_eof(f));

      READLW(info->table_size, f);
      DEBUG2("[HUNK_RELOC] [HEADER] Table size: %ld\n", info->table_size);
      READLW(info->first_hunk, f);
      READLW(info->last_hunk, f);
      info->num_hunks = (info->last_hunk - info->first_hunk) + 1;
      DEBUG2("[HUNK_RELOC] [HEADER] First: %ld Last: %ld Num: %ld\n", info->first_hunk, info->last_hunk, info->num_hunks);
      if (info->hunk_sizes) {
         free(info->hunk_sizes);
         info->hunk_sizes = NULL;
      }
      if (info->hunk_offsets) {
         free(info->hunk_offsets);
         info->hunk_offsets = NULL;
      }
      dsb();
      dmb();
      /* A header that lies about the hunk count must not be able to shrink what is already
         allocated, so ask the helper for at least num_hunks entries and let it grow. */
      if (hunk_grow(info, info->num_hunks ? info->num_hunks : 1u) != 0)
         return -1;
      for (uint32_t i = 0; i < info->table_size; i++) {
         READLW(info->hunk_sizes[i], f);
         DEBUG2("[HUNK_RELOC] [HEADER] Hunk %ld: size %ld (%.8lX)\n", i, info->hunk_sizes[i] * 4, info->hunk_sizes[i] * 4);
      }
      info->header_size = (uint32_t)f_tell(f) - file_offset;
      DEBUG2("[HUNK_RELOC] [HEADER] ~~~~~~~~~~~ Hunk HEADER size is %ld ~~~~~~~~~~~~.\n", info->header_size);
      return 0;
      break;
   case HUNKTYPE_CODE:
      if (hunk_grow(info, (uint32_t)info->current_hunk + 1u) != 0)
         return -1;
      DEBUG2("[HUNK_RELOC] Hunk %d: CODE.\n", info->current_hunk);
      READLW(discard, f);
      info->hunk_offsets[info->current_hunk] = f_tell(f) - file_offset;
      //            discard+=123;
      DEBUG2("[HUNK_RELOC] [CODE] Code hunk size: %ld (%.8lX)\n", discard * 4, discard * 4);
      if((((FSIZE_t)discard) * 4 + f->fptr) >= f_size(f))
         printf("Error in Code hunk size\n");
      f_lseek(f, ((FSIZE_t)discard) * 4 + f->fptr);
      return 0;
      break;
   case HUNKTYPE_DATA:
      if (hunk_grow(info, (uint32_t)info->current_hunk + 1u) != 0)
         return -1;
      DEBUG2("[HUNK_RELOC] Hunk %d: DATA.\n", info->current_hunk);
      READLW(discard, f);
      info->hunk_offsets[info->current_hunk] = f_tell(f) - file_offset;
      DEBUG2("[HUNK_RELOC] [CODE] Data hunk size: %ld (%.8lX)\n", discard * 4, discard * 4);
      if((((FSIZE_t)discard) * 4 + f->fptr) >= f_size(f))
         printf("Error in Data hunk size\n");
      f_lseek(f, ((FSIZE_t)discard) * 4 + f->fptr);
      return 0;
      break;
   case HUNKTYPE_HUNK_RELOC32:
      DEBUG2("[HUNK_RELOC] Hunk %d: RELOC32.\n", info->current_hunk);
      DEBUG2("Processing Reloc32 hunk.\n");
      do {
         READLW(discard, f);
         if (discard && discard != 0xFFFFFFFF) {
            READLW(cur_hunk, f);
            DEBUG2("[HUNK_RELOC] [RELOC32] Relocating %ld offsets pointing to hunk %ld.\n", discard, cur_hunk);
            if(discard>4096)
            {
               printf("Warning!!!!! Relocating %ld offsets > 4096 pointing to hunk %ld.\n",discard, cur_hunk);
            }
            for(uint32_t i = 0; i < discard; i++) {
               READLW(offs32, f);
               DEBUG_SPAMMY("[HUNK_RELOC] [RELOC32] #%d: @%.8X in hunk %d\n", i + 1, offs32, cur_hunk);
               /* reloc_hunks is a count, so it indexes hreloc[], which the caller declares as
                  `HUNK_RELOC relocs[4096]`; every RELOC32 block is counted here and there was no
                  bound at all, so a file with more relocations than that wrote past the end. */
               if (info->reloc_hunks >= HUNK_RELOC_MAX) {
                  printf("[HUNK] reloc table full (%u entries) - stopping\n",
                         (unsigned)HUNK_RELOC_MAX);
                  return -1;
               }
               hreloc[info->reloc_hunks].offset = offs32;
               hreloc[info->reloc_hunks].src_hunk = info->current_hunk;
               hreloc[info->reloc_hunks].target_hunk = cur_hunk;
               info->reloc_hunks++;
            }
         }
      } while(discard && !f_eof(f));
      return 0;
      break;
   case HUNKTYPE_SYMBOL:
      DEBUG2("[HUNK_RELOC] Hunk %d: SYMBOL.\n", info->current_hunk);
      DEBUG2("[HUNK_RELOC] [SYMBOL] Processing Symbol hunk.\n");
      READLW(discard, f);
      do {
         if (discard) {
            char sstr[256];
            memset(sstr, 0x00, 256);
            f_read(f,sstr, discard * 4, &n_bytes);
            READLW(discard, f);
            DEBUG2("[HUNK_RELOC] [SYMBOL] Symbol: %s - %.8lX\n", sstr, discard);
         }
         READLW(discard, f);
      } while (discard && !f_eof(f));
      /* Return 0 like every other case: falling through to the `default` returned -1, and
       * process_hunks() stops at the first -1 - so the driver's DATA and BSS hunks (every one
       * after its symbol table) never got an entry in hunk_offsets[], and reloc_hunk() patched
       * their pointers with whatever malloc had left there. Those pointers changed from boot to
       * boot, which is why the guest walked into empty Zorro III space only sometimes
       * (measured: bus error at 0x6E0A301C in exec's page-table walk, right after the FS
       * copies). Measured in all three z3660_scsi.rom images: parsing stopped at the first
       * SYMBOL, before hunk 1 (DATA) and hunk 2 (BSS) were ever seen. */
      return 0;
      break;
   case HUNKTYPE_BSS:
      if (hunk_grow(info, (uint32_t)info->current_hunk + 1u) != 0)
         return -1;
      DEBUG2("[HUNK_RELOC] Hunk %d: BSS.\n", info->current_hunk);
      READLW(discard, f);
      info->hunk_offsets[info->current_hunk] = f_tell(f) - file_offset;
      DEBUG2("[HUNK_RELOC] [BSS] Skipping BSS hunk. Size: %ld\n", discard * 4);
      /* Remember it: this memory is NOT initialised by the copy and must be
       * zeroed by the caller (see HUNK_INFO). */
      info->bss_offset = f_tell(f) - file_offset;
      info->bss_size   = discard * 4;
      add_size += (discard * 4);
      return 0;
      break;
   case HUNKTYPE_END:
      DEBUG2("[HUNK_RELOC] END: Ending hunk %d.\n", info->current_hunk);
      info->current_hunk++;
      return 0;
      break;
   default:
      DEBUG2("[!!!HUNK_RELOC] Unknown hunk type %.8lX! Can't process!\n", index);
      break;
   }

   return -1;
}

void reloc_hunk(HUNK_RELOC *h, uint8_t *buf, HUNK_INFO *i, int debug) {
   uint32_t rel = i->hunk_offsets[h->target_hunk];
   uint32_t *src_ptr = (uint32_t *)(&buf[i->hunk_offsets[h->src_hunk] + h->offset]);

   uint32_t src = be32toh(*src_ptr);
   uint32_t dst = src + i->base_offset + rel;
   DEBUG3("[HUNK-RELOC] %.8lX -> %.8lX\n", src, dst);
   *src_ptr = htobe32(dst);
}

void process_hunks(FIL *in, HUNK_INFO *h_info, HUNK_RELOC *r, uint32_t offset, int debug) {
   unsigned int n_bytes;
   READLW(lw, in);
   DEBUG2("Hunk ID: %.8lX (%s)\n", lw, hunk_id_name(lw));

   file_offset = offset;
   add_size = 0;
   while (!f_eof(in) && process_hunk(lw, h_info, in, r, debug) != -1) {
      READLW(lw, in);
      if (f_eof(in)) goto end_parse;
      DEBUG2("Hunk ID: %.8lX (%s)\n", lw, hunk_id_name(lw));
      DEBUG2("File pos: %.8llX\n", f_tell(in));// - file_offset);
   }
   end_parse:;
   DEBUG2("Done processing hunks.\n");
   /* "Hunk ID: 00000000 (UNKNOWN HUNK TYPE)" at the end of a stream is normally just EOF: the
      loader reads one long past the last hunk and finds 0 / padding. It is only a truncation if
      the parse stopped well short of the file, so print both numbers and the gap - that is the
      only way to tell "file truncated on the SD" from "nothing left to read".
      Always compiled in on purpose: it is one line per file loaded, and a diagnostic that needs
      a -D on the command line never gets built when someone else runs plain `make`. */
   {
      uint32_t consumed = (uint32_t)f_tell(in);
      uint32_t total    = (uint32_t)f_size(in);
      printf("[HUNK] parse end: file %lu B, consumed %lu B, left %lu B (hunks %u)\n",
             (unsigned long)total, (unsigned long)consumed,
             (unsigned long)(total - consumed), (unsigned)h_info->num_hunks);
   }
}

void reloc_hunks(HUNK_RELOC *r, uint8_t *buf, HUNK_INFO *h_info, int debug) {
   DEBUG2("[HUNK-RELOC] Relocating %ld offsets.\n", h_info->reloc_hunks);
   for (uint32_t i = 0; i < h_info->reloc_hunks; i++) {
      DEBUG3("[HUNK-RELOC] Relocating offset %ld.\n", i);
      reloc_hunk(&r[i], buf, h_info, debug);
   }
   DEBUG2("[HUNK-RELOC] Done relocating offsets.\n");
}

struct LoadSegBlock {
   uint32_t   lsb_ID;
   uint32_t   lsb_SummedLongs;
   int32_t    lsb_ChkSum;
   uint32_t   lsb_HostID;
   uint32_t   lsb_Next;
   uint32_t   lsb_LoadData[PISCSI_MAX_BLOCK_SIZE / 4];
};
#define	LOADSEG_IDENTIFIER 0x4C534547
void check_exist(char *path);

int load_lseg(PISCSI_DEV *d, uint8_t **buf_p, HUNK_INFO *i, HUNK_RELOC *relocs, uint32_t block_size) {
   if (d->fd == 0)
      return -1;

   if (block_size == 0)
      block_size = 512;

   uint8_t *block = malloc(block_size);
   uint32_t next_blk = 0;
   struct LoadSegBlock *lsb = (struct LoadSegBlock *)block;
   unsigned int n_w_bytes;
   unsigned int n_r_bytes;
   if(d->fd>(FIL *)1)
   {
      f_read(d->fd, block, block_size,&n_r_bytes);
   }
   else
   {
      //DRESULT res =
      disk_read(0,block,d->fshd_offs/d->block_size+1 + d->start_block,1);
   }
   if (BE(lsb->lsb_ID) != LOADSEG_IDENTIFIER) {
      DEBUG("[LOAD_LSEG] Attempted to load a non LSEG-block: %.8lX\n", BE(lsb->lsb_ID));
      goto fail;
   }
   check_exist(DEFAULT_ROOT "data");

   char *filename = DEFAULT_ROOT "data/lsegout.bin";
   FIL out;
   f_open(&out,filename, FA_READ|FA_WRITE|FA_CREATE_ALWAYS);
   //    f_open(&out,filename, FA_READ|FA_WRITE|FA_OPEN_APPEND);
   uint32_t totalbytes=0;
   do {
      DEBUG("[LOAD_LSEG] LSEG ID:%08lX (4C534547=LSEG)\n",BE(lsb->lsb_ID));
      DEBUG("[LOAD_LSEG] Longs: %ld HostID: %ld\n", BE(lsb->lsb_SummedLongs), BE(lsb->lsb_HostID));
      DEBUG("[LOAD_LSEG] Next: %ld LoadData: %p\n", BE(lsb->lsb_Next), (void *)lsb->lsb_LoadData);
      //    next_blk = BE(lsb->lsb_Next);
      f_write(&out,lsb->lsb_LoadData, block_size - 20, &n_w_bytes);
      if(n_w_bytes!=block_size - 20)
         printf("[LSEG] Error write n_w_bytes=%d != %ld (%s)\n",n_w_bytes,block_size - 20,filename);
      totalbytes+=n_w_bytes;
      next_blk = BE(lsb->lsb_Next);
      if(next_blk == 0xFFFFFFFF)
         break;
      if(d->fd>(FIL *)1)
      {
         if((((FSIZE_t)next_blk) * block_size) >= f_size(d->fd))
            printf("Error in LSEG data hunk size\n");
         f_lseek(d->fd, ((FSIZE_t)next_blk) * block_size);
         f_read(d->fd, block, block_size,&n_r_bytes);
         if(f_eof(d->fd))
            break;
      }
      else
      {
         //DRESULT res =
         disk_read(0,block,next_blk + d->start_block,1);
      }
   } while (next_blk != 0xFFFFFFFF);

   uint32_t file_size = f_tell(&out);
   DEBUG("lsegout.bin file size %ld %ld\n",file_size,totalbytes);
   f_lseek(&out, 0);
   uint8_t *buf = malloc(file_size + 1024);
   unsigned int n_bytes;
   f_read(&out,buf, file_size, &n_bytes);

   f_lseek(&out, 0);
   process_hunks(&out, i, relocs, 0x0, 0);
   f_close(&out);
   *buf_p = buf;
   i->byte_size = file_size;
   i->alloc_size = file_size + add_size;

   return 0;

   fail:;
   if (block)
      free(block);

   return -1;
}

int load_fs(PISCSI_FS *fs, char *dosID) {
   char filename[256];
   memset(filename, 0x00, 256);
   sprintf(filename, DEFAULT_ROOT "data/fs/%c%c%c.%d", dosID[0], dosID[1], dosID[2], dosID[3]);

   FIL in;
   int ret = f_open(&in,filename, FA_READ);
   if (ret != FR_OK)
      return -1;

   //    fseek(in, 0, SEEK_END);
   uint32_t file_size = f_size(&in);//f_tell(in);
   f_lseek(&in, 0);

   fs->binary_data = malloc(file_size);
   unsigned int n_bytes;
   f_read(&in,fs->binary_data, file_size, &n_bytes);
   f_lseek(&in, 0);
   process_hunks(&in, &fs->h_info, fs->relocs, 0x0, 0);
   fs->h_info.byte_size = file_size;
   fs->h_info.alloc_size = file_size + add_size;

   f_close(&in);
   return 0;
}
