/*
 * z3660_w3d_queue.h — the command queue between Warp3D.library (68k) and the ARM.
 *
 * Today every W3D_* call is one round trip: the 68k fills a single W3DData struct, cleans the
 * cache, writes REG_ZZ_W3D_OP and reads REG_ZZ_W3D_STATUS back. With 100+ opcodes and a few
 * thousand triangles per frame that is the guest spending its time waiting for the ARM, which is
 * the opposite of what BigMig 3Dx2 does ("one call for a whole batch of commands, so the 68k is
 * left with the game itself").
 *
 * This is the replacement transport: a ring of commands in the RTG memory both sides can see. The
 * 68k appends and never waits; the doorbell that asks the ARM to run the ring is written once per
 * batch instead of once per call.
 *
 * A command carries a copy of the argument block, not a pointer to it. That is deliberate: with a
 * single shared W3DData the second call would overwrite the arguments of the first before the ARM
 * had read them, which is why the current driver cannot simply queue opcodes. Copying 112 bytes
 * per command costs a memcpy on the 68k and buys correctness without touching a single opcode
 * body on either side.
 *
 * Endianness: the argument block travels as it always has - the 68k writes it big endian and the
 * ARM swaps the fields it uses, so the queue moves bytes and nothing else. The ring HEADER is the
 * exception and cannot be: its fields are numbers both sides interpret, and the two sides
 * disagree. They live in memory big endian (the 68k's order) and the ARM converts on access. See
 * the note under the includes.
 *
 * Cache: the RTG memory is not coherent. The 68k must clean what it wrote before the doorbell and
 * the ARM must discard what it has cached before reading, which is what the platform hooks are
 * for.
 *
 * This file and w3d_queue.c are byte-identical to the copies in
 * z3660_dev/Z3660/src/z3660_rtg_lib/ (the firmware side). The drivers repo builds inside a
 * container and the firmware is a separate tree, so they cannot be shared by path: edit both or
 * neither, and compare with shasum before believing they agree.
 */

#ifndef Z3660_W3D_QUEUE_H_
#define Z3660_W3D_QUEUE_H_

#include <stdint.h>

/* ------------------------------------------------------------------------- */
/* Byte order of the ring header                                             */
/* ------------------------------------------------------------------------- */

/* The header fields are numbers both sides interpret, and the two sides do not agree on byte
 * order: the 68k is big endian and the ARM is little endian. They are stored big endian - the
 * 68k's own order, which is what that side writes without doing anything - and the ARM converts on
 * every access.
 *
 * This is not tidiness. The handshake used to compare a raw word, so the 68k wrote 0x57335131 and
 * the ARM read 0x31513357: a firmware that answered perfectly still looked like one that did not
 * know the ring, and every call stayed on the slow path. head and tail had the same defect, and
 * the first command queued would have been read as command 16777216.
 *
 * The command payload is NOT converted: a copy of the argument block must arrive exactly as the
 * 68k wrote it, because every opcode body already swaps each field it reads.
 *
 * The host test runs both ends on one little endian machine, using these same accessors, so it
 * still proves the ring logic - but only the board proves the byte order. */
#if defined(__BYTE_ORDER__) && (__BYTE_ORDER__ == __ORDER_BIG_ENDIAN__)
#define W3DQ_HDR(x)     (x)
#else
#define W3DQ_HDR(x)     (__builtin_bswap32(x))
#endif

static inline uint32_t w3dq_hdr_get(const volatile uint32_t *v)
{
    return W3DQ_HDR(*v);
}

static inline void w3dq_hdr_set(volatile uint32_t *v, uint32_t x)
{
    *v = W3DQ_HDR(x);
}


/* How far the transport is allowed to go. Bisecting a hang that happens before the first command is
 * ever sent needs the ring *compiled in* but not used: 2 formats nothing and never queues, 1 formats
 * and then behaves like the old driver, 0 is the ring. */
#ifndef W3DQ_STAGE
#define W3DQ_STAGE 0
#endif

/* Publish with a full cache flush instead of trusting CachePostDMA on the ring range.
 *
 * Measured on the board: the header (32 bytes, line aligned) arrives and the command (116 bytes,
 * 32 bytes further in) arrives as all zeros, in the same call. So the header's writeback works and
 * the command's does not - the range is not what the ROM's DMA bookkeeping expects. CacheClearU is
 * the CPU's own instruction and cannot be talked out of it. */
#ifndef W3DQ_CLEAN_ALL
#define W3DQ_CLEAN_ALL 1
#endif

#define W3DQ_MAGIC      0x57335131u     /* "W3Q1" */
#define W3DQ_SLOTS      256u            /* power of two, one frame of calls fits easily */
#define W3DQ_ARG_WORDS  28u             /* sizeof(struct W3DData) / 4, checked below */

/* How many times the producer looks for room before dropping a command. Only reached when the ring
 * is full and the ARM has not run it yet: waiting is right (the ring recovers), dropping is wrong
 * (the ring stays full and every later command takes the slow path for ever). */
#define W3DQ_WAIT_ROOM_SPINS 100000u

/* Re-ring an idle ring when the ARM still owes work: `flush` promises that everything up to head
 * has run, and with the doorbell only *recording* the batch, the run happens on the next opcode, so
 * an idle flush does have to look. On by default because the host test says it is part of the
 * contract; its cost is one range cache operation, not the whole cache. */
#ifndef W3DQ_FLUSH_PARANOID
#define W3DQ_FLUSH_PARANOID 1
#endif
#define W3DQ_OP_MASK    0xFFFFu

typedef struct
{
    /* A number, like the header fields above it and unlike the argument block below: stored big
     * endian and converted on access. Read raw, the opcode of command 1 arrives as 0x01000000,
     * the mask keeps its low 16 bits and the ARM runs command 1 as opcode 0 - which is
     * W3D_OP_CREATECONTEXT, so a queued state change re-created the context and the app froze. */
    uint32_t op;                        /* w3d_op in the low 16 bits, flags above */
    uint32_t arg[W3DQ_ARG_WORDS];       /* the argument block exactly as the 68k wrote it */
} w3dq_cmd_t;

typedef struct
{
    volatile uint32_t head;             /* 68k only: next slot to fill. Free running. */
    volatile uint32_t tail;             /* ARM only: next slot to run. Free running. */
    volatile uint32_t doorbells;        /* 68k only: how many times the ARM was asked to run */
    volatile uint32_t status;           /* ARM only: result of the last op that needed one */
    uint32_t magic;
    uint32_t slots;
    uint32_t cmd_bytes;
    /* ARM only, and the whole point of it: it writes W3DQ_MAGIC here when it runs the ring. The
     * library asks once at open time and falls back to the old transport if nobody answers, so a
     * library newer than the firmware cannot hang a program. */
    volatile uint32_t arm_abi;
    w3dq_cmd_t cmd[W3DQ_SLOTS];
} w3dq_t;

/* ------------------------------------------------------------------------- */
/* The header, from either side                                              */
/* ------------------------------------------------------------------------- */

/* What the 68k has reached. The ARM reads it after invalidating the header range. */
static inline uint32_t w3dq_head(const w3dq_t *r)    { return w3dq_hdr_get(&r->head); }
static inline uint32_t w3dq_tail(const w3dq_t *r)    { return w3dq_hdr_get(&r->tail); }
static inline uint32_t w3dq_slots(const w3dq_t *r)   { return w3dq_hdr_get(&r->slots); }
static inline uint32_t w3dq_magic(const w3dq_t *r)   { return w3dq_hdr_get(&r->magic); }
static inline uint32_t w3dq_cmd_bytes(const w3dq_t *r) { return w3dq_hdr_get(&r->cmd_bytes); }

/* The answer the library waits for: this firmware runs the ring. */
static inline uint32_t w3dq_arm_abi(const w3dq_t *r) { return w3dq_hdr_get(&r->arm_abi); }
static inline void w3dq_arm_answer(w3dq_t *r)        { w3dq_hdr_set(&r->arm_abi, W3DQ_MAGIC); }

/* ------------------------------------------------------------------------- */
/* 68k side (the library)                                                    */
/* ------------------------------------------------------------------------- */

typedef struct
{
    /* Clean the range so the ARM sees it. addr/len are card addresses. */
    void (*clean)(void *ctx, uint32_t addr, uint32_t len);
    /* Discard the range so the 68k sees what the ARM wrote. */
    void (*invalidate)(void *ctx, uint32_t addr, uint32_t len);
    /* One register write: "look at the ring, run up to head". The head travels in the register
     * itself, in its upper half, because the header line is written by both processors (head by
     * the 68k, tail and the answer by the ARM) and that ping-pong cost three separate defects:
     * the magic, the opcode and finally a head that read 7 in one place and 4 in another. A
     * number that decides how much work to do should not have to survive a shared cache line.
     *
     * It still carries nothing into the argument block: that belongs to the call the 68k is about
     * to make, and writing it here would corrupt it. */
    void (*doorbell)(void *ctx, uint32_t head);
} w3dq_platform_t;

typedef struct
{
    w3dq_t *ring;                       /* where it lives in card memory */
    uint32_t ring_addr;                /* its card address, for the cache hooks */
    uint32_t cmd_addr;                 /* addr of cmd[0], for the same reason */
    uint32_t flushed;                  /* head at the last doorbell */
    const w3dq_platform_t *plat;
    void *ctx;
} w3dq_producer_t;

void w3dq_producer_init(w3dq_producer_t *p, w3dq_t *ring, uint32_t ring_addr,
                        const w3dq_platform_t *plat, void *ctx);

/* Appends one command. Returns 0 when it was queued without waiting, 1 when it had to ring the
 * doorbell first (the ring was full), and -1 if it could not be queued at all — which in the real
 * driver cannot happen, because the doorbell is a round trip and the ARM has always made room by
 * the time it returns. */
int w3dq_push(w3dq_producer_t *p, uint32_t op, const void *args, uint32_t words);

/* Rings the doorbell now, so the ARM runs everything queued. Used at the end of a batch and
 * before any call that needs an answer. */
void w3dq_flush(w3dq_producer_t *p);

/* ------------------------------------------------------------------------- */
/* ARM side (the firmware)                                                   */
/* ------------------------------------------------------------------------- */

typedef void (*w3dq_run_fn)(void *ctx, uint32_t op, const void *args);

typedef struct
{
    w3dq_t *ring;
    uint32_t cmd_addr;
    void *ctx;                         /* for the invalidate hook below */
    void (*invalidate)(void *ctx, uint32_t addr, uint32_t len);
} w3dq_consumer_t;

void w3dq_consumer_init(w3dq_consumer_t *c, w3dq_t *ring, uint32_t cmd_addr,
                        void (*invalidate)(void *ctx, uint32_t addr, uint32_t len), void *ctx);

/* Runs everything the 68k has queued, up to head, in order, and returns how many commands it
 * ran. Safe to call with nothing queued, and safe to call with a head older than what a previous
 * call ran. head is ring->head as the caller read it after invalidating that range. */
uint32_t w3dq_run(w3dq_consumer_t *c, uint32_t head, w3dq_run_fn run, void *run_ctx);

/* ------------------------------------------------------------------------- */
/* Which head to run up to                                                   */
/* ------------------------------------------------------------------------- */

/* The board showed the ring's own header lagging two commands behind the producer: a batch of three
 * pointers ran only the first and the draw then read stale arrays. So the head the producer declares
 * in the doorbell wins whenever it is ahead of what the header says - but neither number is trusted:
 * both are memory the guest writes, and both are clamped to one ring's worth.
 *
 * declared16 is the 16-bit count from the doorbell; mem_head is what this side read in the header. */
uint32_t w3dq_head_pick(uint32_t declared16, uint32_t mem_head, uint32_t tail, uint32_t slots);


#endif /* Z3660_W3D_QUEUE_H_ */
