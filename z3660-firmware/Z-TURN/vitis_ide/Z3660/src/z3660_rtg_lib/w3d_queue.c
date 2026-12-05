/*
 * w3d_queue.c — both ends of the command queue described in common/z3660_w3d_queue.h.
 *
 * The two ends live in one file on purpose: they are one contract, and the host test runs them
 * against each other. The 68k library compiles the producer, the ARM firmware compiles the
 * consumer, and neither needs the other's headers.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "w3d_queue.h"   /* same directory here, or found with -I on the firmware side */

#include <stddef.h>

/* ------------------------------------------------------------------------- */
/* 68k: the producer                                                         */
/* ------------------------------------------------------------------------- */

void w3dq_producer_init(w3dq_producer_t *p, w3dq_t *ring, uint32_t ring_addr,
                        const w3dq_platform_t *plat, void *ctx)
{
    p->ring = ring;
    p->ring_addr = ring_addr;
    p->cmd_addr = ring_addr + (uint32_t)offsetof(w3dq_t, cmd);
    p->plat = plat;
    p->ctx = ctx;

    /* Format the ring every time, even when the header still looks like ours.
     *
     * It used to be left alone "so a library reopened after another program used the card does
     * not throw away queued work", and that is wrong for the case that actually happens: a run
     * that froze leaves commands behind with pointers into memory the next program does not own,
     * the header still carries the magic, so the next library accepted it as its own and replayed
     * them - and froze at the same point, looking like the first bug was still there.
     *
     * A library init is a new owner. Anything queued by a previous owner is not work to preserve,
     * it is poison. The ring header is one cache line and formatting it costs nothing. */
    w3dq_hdr_set(&ring->head, 0u);
    w3dq_hdr_set(&ring->tail, 0u);
    w3dq_hdr_set(&ring->doorbells, 0u);
    w3dq_hdr_set(&ring->status, 0u);
    w3dq_hdr_set(&ring->slots, W3DQ_SLOTS);
    w3dq_hdr_set(&ring->cmd_bytes, (uint32_t)sizeof(w3dq_cmd_t));
    w3dq_hdr_set(&ring->magic, W3DQ_MAGIC);
    p->flushed = 0u;
}

static void w3dq_clean_cmds(w3dq_producer_t *p, uint32_t from, uint32_t to)
{
    const uint32_t slots = w3dq_slots(p->ring);

    while (from != to)
    {
        const uint32_t slot = from & (slots - 1u);
        const uint32_t left = to - from;
        uint32_t run = slots - slot;

        if (run > left)
        {
            run = left;
        }
        p->plat->clean(p->ctx, p->cmd_addr + (slot * (uint32_t)sizeof(w3dq_cmd_t)),
                       run * (uint32_t)sizeof(w3dq_cmd_t));
        from += run;
    }
}

void w3dq_flush(w3dq_producer_t *p)
{
    const uint32_t head = w3dq_head(p->ring);

    if (head != p->flushed)
    {
        /* Everything appended since the last time, and the header, before the ARM is told to look. */
        w3dq_clean_cmds(p, p->flushed, head);
        p->plat->clean(p->ctx, p->ring_addr, (uint32_t)offsetof(w3dq_t, cmd));

        /* Read the head back before ringing. The board showed what happens without this: the ARM
         * took the doorbell, read the header out of DDR and got head 0 while this side had already
         * written 1 - the register write overtook the memory write, because they leave through
         * different paths and nothing forces the order between them. Reading the same location
         * forces this side's store to complete before the doorbell goes out. */
        (void)w3dq_head(p->ring);

        w3dq_hdr_set(&p->ring->doorbells, w3dq_hdr_get(&p->ring->doorbells) + 1u);
        p->plat->doorbell(p->ctx, head);
        p->flushed = head;
        return;
    }

    /* Nothing has been appended since the last doorbell, so there is nothing to make the ARM run:
     * everything up to head has already been rung and the batch was run inside that doorbell's
     * acknowledgement. The old code rang again here "in case the ARM owes work", which is a
     * register write and a cache operation on every single synchronous call - the most expensive
     * part of a call that has nothing to do with the ring. */
#if W3DQ_FLUSH_PARANOID
    p->plat->invalidate(p->ctx, p->ring_addr, (uint32_t)offsetof(w3dq_t, cmd));
    if (w3dq_tail(p->ring) != head)
    {
        w3dq_hdr_set(&p->ring->doorbells, w3dq_hdr_get(&p->ring->doorbells) + 1u);
        p->plat->doorbell(p->ctx, head);
        p->plat->invalidate(p->ctx, p->ring_addr, (uint32_t)offsetof(w3dq_t, cmd));
    }
#endif
}

int w3dq_push(w3dq_producer_t *p, uint32_t op, const void *args, uint32_t words)
{
    w3dq_t *q = p->ring;
    const uint32_t *src = (const uint32_t *)args;
    uint32_t head, slot, i;
    int rang = 0;

    if (words > W3DQ_ARG_WORDS)
    {
        words = W3DQ_ARG_WORDS;
    }

    head = w3dq_head(q);
    if ((head - w3dq_tail(q)) >= w3dq_slots(q))
    {
        /* Ring full: ask the ARM to run what is there and take the space back. */
        w3dq_flush(p);
        ++rang;
        head = w3dq_head(q);

        /* And if it has not answered yet, wait for it instead of giving up. Giving up was the
         * wrong answer: the caller falls back to the slow path for that one command, but the ring
         * stays full, so every later command falls back too - the ring ends up carrying nothing and
         * the application pays a doorbell and a cache operation per call for no transport at all.
         * That is exactly what the board measured: the command counter stopped on the first burst
         * and the frame rate dropped below the plain synchronous driver.
         *
         * Bounded, because a firmware that never runs the ring must not hang the application; past
         * the bound the command is still dropped rather than overwriting one the ARM has not
         * executed. */
        {
            uint32_t spins;
            for (spins = 0u; spins < W3DQ_WAIT_ROOM_SPINS; ++spins)
            {
                if ((head - w3dq_tail(q)) < w3dq_slots(q))
                {
                    break;
                }
                p->plat->invalidate(p->ctx, p->ring_addr, (uint32_t)offsetof(w3dq_t, cmd));
            }
        }
        if ((head - w3dq_tail(q)) >= w3dq_slots(q))
        {
            return -1;
        }
    }

    slot = head & (w3dq_slots(q) - 1u);
    w3dq_hdr_set(&q->cmd[slot].op, op & W3DQ_OP_MASK);
    for (i = 0u; i < words; ++i)
    {
        q->cmd[slot].arg[i] = src[i];
    }
    for (; i < W3DQ_ARG_WORDS; ++i)
    {
        q->cmd[slot].arg[i] = 0u;
    }

    w3dq_hdr_set(&q->head, head + 1u);
    return rang;
}

/* ------------------------------------------------------------------------- */
/* ARM: the consumer                                                         */
/* ------------------------------------------------------------------------- */

void w3dq_consumer_init(w3dq_consumer_t *c, w3dq_t *ring, uint32_t cmd_addr,
                        void (*invalidate)(void *ctx, uint32_t addr, uint32_t len), void *ctx)
{
    c->ring = ring;
    c->cmd_addr = cmd_addr;
    c->invalidate = invalidate;
    c->ctx = ctx;
}

uint32_t w3dq_head_pick(uint32_t declared16, uint32_t mem_head, uint32_t tail, uint32_t slots)
{
    uint32_t dm;
    uint32_t dd;

    if (slots == 0u)
    {
        return tail;
    }

    /* Two distances from the tail, both as 16-bit differences: the head rides the doorbell as a
     * half word, and comparing distances rather than absolute values is what makes the wrap at
     * 65536 fall out on its own. */
    dm = (uint32_t)(uint16_t)((uint16_t)mem_head - (uint16_t)tail);
    dd = (uint32_t)(uint16_t)((uint16_t)declared16 - (uint16_t)tail);

    /* A distance that does not fit in one ring is not a count: it is a number that arrived wrong,
     * a guest that wrote nonsense, or a header that is stale and now sits behind the tail (which a
     * 16-bit subtraction turns into almost 65536). The safe reading is to run nothing at all and
     * let the next pass try again: running a ring's worth of commands on a number nobody trusts is
     * how a stale header turns into garbage execution. */
    if (dm > slots)
    {
        dm = 0u;
    }
    if (dd > slots)
    {
        dd = 0u;
    }

    return tail + (dm > dd ? dm : dd);
}

uint32_t w3dq_run(w3dq_consumer_t *c, uint32_t head, w3dq_run_fn run, void *run_ctx)
{
    w3dq_t *q = c->ring;
    uint32_t tail;
    uint32_t done = 0u;
    const uint32_t slots = w3dq_slots(q);

    /* Never trust the ring header: it lives in memory the guest writes, and a wrong slot count
     * turns the mask into 0xFFFFFFFF, puts the slot far outside the ring and reads that address -
     * a data abort with no handler behind it, which takes the core down and leaves the guest
     * waiting for an acknowledgement for ever. That is a hard freeze caused by a number, so the
     * count is checked before it is used and a ring that does not look sane runs nothing. */
    if (slots == 0u || slots > W3DQ_SLOTS || (slots & (slots - 1u)) != 0u)
    {
        return 0u;
    }

    tail = w3dq_tail(q);

    /* A head that has already been run is not an error: the doorbell carries the head at the
     * moment it was written and a second look at the same ring must not run anything twice. */
    if ((int32_t)(head - tail) <= 0)
    {
        return 0u;
    }
    /* And it cannot be further than the ring: that would mean the 68k lapped the ARM, which the
     * producer prevents by draining when full. */
    if ((head - tail) > slots)
    {
        head = tail + slots;
    }

    while (tail != head)
    {
        const uint32_t slot = tail & (slots - 1u);
        const uint32_t cmd = c->cmd_addr + (slot * (uint32_t)sizeof(w3dq_cmd_t));

        /* The 68k cleaned after writing, but the ARM may hold an older line of its own. */
        if (c->invalidate != NULL)
        {
            c->invalidate(c->ctx, cmd, (uint32_t)sizeof(w3dq_cmd_t));
        }

        run(run_ctx, w3dq_hdr_get(&q->cmd[slot].op) & W3DQ_OP_MASK, q->cmd[slot].arg);
        ++tail;
        ++done;
    }

    w3dq_hdr_set(&q->tail, tail);
    return done;
}
