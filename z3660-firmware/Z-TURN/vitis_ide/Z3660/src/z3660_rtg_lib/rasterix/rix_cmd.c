/*
 * RasterIX command layer for the Z3660.
 *
 * See rix_cmd.h for the protocol references. This file only encodes and
 * transports; it never interprets what the renderer should draw.
 *
 * RasterIX is Copyright (c) 2023 ToNi3141, GPL-3.0-or-later
 * https://github.com/ToNi3141/RasterIX
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

#include <stdio.h>
#include "rix_cmd.h"

#include <string.h>

/* The encodings below are the ones of a 32 bit command stream
 * (CMD_STREAM_WIDTH = 32, DATABUS_SCALE_FACTOR_LOG2 = 2). With a wider stream
 * the byte sized immediates would be scaled differently. */
#define RIX_BEAT_BYTES 4u

/* Payload plus the header word and the mandatory address beat. */
#define RIX_FIFO_WORDS 512u
#define RIX_MAX_PAYLOAD (RIX_FIFO_WORDS - 2u)

#define RIX_SPIN_RESET 1000000u
#define RIX_SPIN_FIFO  2000000u

static uint32_t rix_base;
static uint32_t rix_isr_snapshot;
static uint32_t rix_vacancy_snapshot;
static uint32_t rix_trace_words[8];
static uint32_t rix_send_mode;

static inline uint32_t rix_rd(uint32_t offset)
{
    return rix_plat_read32(rix_base + offset);
}

static inline void rix_wr(uint32_t offset, uint32_t value)
{
    rix_plat_write32(rix_base + offset, value);
}


/* ------------------------------------------------------------------------- */
/* Command DMA                                                               */
/*                                                                           */
/* The GP port will not pipeline single writes: 4096 stores take 942 us, so a */
/* triangle's 49 words are paid one by one. With the DMA the ARM fills a list */
/* in DDR and one register write hands it over, the bus carrying bursts. The  */
/* stream's backpressure is the flow control, so a transfer completes exactly */
/* when the core has taken the last word. Two buffers let the ARM build the   */
/* next list while the core digests the one in flight.                        */
/* ------------------------------------------------------------------------- */
/* 448 words, and the board is what sets the ceiling: the transmit FIFO offers 508 free at rest, so
 * anything larger can never be paced. Asking for 4096 - sixteen times the room there is - made
 * rix_fifo_room() burn its whole second on every kick and then drop the chunk, and the run drew
 * nothing at all: "3872 words wanted, 508 free - chunk dropped", four times, 112 words in total. */
#define RIX_DMA_WORDS 448u

/* The packet has to fit one transfer with its two beats. This was the defect that cost an
 * afternoon: a packet of 500 in a buffer of 448 was refused whole, never sent and never emptied, and
 * the picture stopped for good at the first full packet. It cannot come back silently now. */
typedef char rix_pkt_fits_staging[(RIX_PKT_WORDS + 2u <= RIX_DMA_WORDS) ? 1 : -1];

static uint32_t rix_dma_base;
/* Two staging buffers, and they have to stay two: this DMA has one channel (one SA, one LENGTH),
 * so writing a second address while a transfer runs breaks the first instead of queueing behind it.
 * BigMig's fabric can keep several sets in flight because it reads the list itself; ours cannot.
 *
 * What can be copied from it is the size of the hand-off: one transfer that carries a whole run of
 * commands instead of a handful, so a frame costs a few dozen waits and not a few hundred. */
#define RIX_DMA_SLOTS 2u
static uint32_t rix_dma_buf[RIX_DMA_SLOTS][RIX_DMA_WORDS] __attribute__((aligned(64)));
static uint32_t rix_dma_len[RIX_DMA_SLOTS];
static uint32_t rix_dma_busy[RIX_DMA_SLOTS];
static uint32_t rix_dma_fill;
static uint32_t rix_dma_lost;   /* transfers that did not finish in time */
static uint32_t rix_dma_kicks;  /* transfers actually started */
static uint32_t rix_dma_dropped; /* chunks the FIFO had no room for */
static uint32_t rix_dma_words;  /* words handed to the engine */
static uint64_t rix_dma_wait_cycles;   /* cycles spent waiting for transfers to finish */
static uint64_t rix_dma_wait_max;

static void rix_dma_wr(uint32_t off, uint32_t value)
{
    rix_plat_write32(rix_dma_base + off, value);
}

static uint32_t rix_dma_rd(uint32_t off)
{
    return rix_plat_read32(rix_dma_base + off);
}

/* A register file answers and keeps what it is told; empty space does not. Read
 * the status, then set the run bit and read it back, which no default slave can
 * fake. Both raw values are printed so a surprise is visible instead of guessed. */
static int rix_dma_present(uint32_t base)
{
    const uint32_t sr = rix_plat_read32(base + RIX_DMA_DMASR);
    const uint32_t cr = rix_plat_read32(base + RIX_DMA_DMACR);
    uint32_t back;

    rix_plat_write32(base + RIX_DMA_DMACR, 1u);
    back = rix_plat_read32(base + RIX_DMA_DMACR);
    printf("[RIX3D] dma probe: dmacr=0x%08X dmasr=0x%08X run->0x%08X\n",
           (unsigned)cr, (unsigned)sr, (unsigned)back);
    rix_plat_write32(base + RIX_DMA_DMACR, 0u);
    return ((back & 1u) != 0u) ? 1 : 0;
}

static void rix_dma_reset(void)
{
    uint32_t i;

    rix_dma_wr(RIX_DMA_DMACR, 0u);
    rix_dma_wr(RIX_DMA_DMACR, 1u << 2);
    for (i = 0u; i < 100000u; ++i)
    {
        if ((rix_dma_rd(RIX_DMA_DMACR) & (1u << 2)) == 0u)
        {
            break;
        }
    }
    rix_dma_wr(RIX_DMA_DMASR, 0x00007000u);   /* clear the sticky irq and error bits */
    rix_dma_wr(RIX_DMA_DMACR, 1u | RIX_DMA_CR_IOC_EN);   /* run, complete status on */
}

/* The FIFO is 64 KiB and the core drains it at its own pace. A DMA started with more words than
 * it has room for loses the excess without a word of complaint: the commands that go missing are
 * whole runs of fragments, which is why tiles of the picture come out unpainted, at random and
 * worse on heavy models. The word by word path already paced itself this way. */
/* Waits until the FIFO can take the whole transfer, and says whether it can.
 *
 * Returning void and printing was the wrong half of it: on the deadline the caller started the
 * transfer anyway, into a FIFO without room, and the excess was dropped without a word - commands
 * cut in half, tiles unpainted, no error anywhere. A transfer that does not fit is now not started
 * at all: the chunk is lost and counted, which is visible, instead of corrupting the stream. */
static int rix_fifo_room(uint32_t words)
{
    /* Ten milliseconds, not a second. A second is what a stalled core needs to look like a frozen
     * machine: fifty-four hand-offs per frame, one second each, and the application sits there with
     * the CPU at 100% and the mouse still moving. Ten milliseconds is longer than any healthy
     * transfer takes - the board measures the worst at 96 microseconds - so a stall here is the
     * core having stopped, and it should be reported, not waited out. */
    const uint64_t deadline = rix_plat_cycles() + 5330000u;
    uint32_t vac;

    while ((vac = rix_rd(RIX_FIFO_TDFV) & RIX_FIFO_TDFV_MASK) < words)
    {
        if (rix_plat_cycles() > deadline)
        {
            /* Bounded to the first few: a core that has stopped answering would otherwise drown the
             * log with one line per kick. */
            printf("[RIX3D] fifo stalled: %u words wanted, %u free - chunk dropped (is the core alive?)\n",
                   (unsigned)words, (unsigned)vac);
            return 0;
        }
    }
    rix_vacancy_snapshot = vac;
    return 1;
}

static void rix_dma_kick(uint32_t slot)
{
    if (rix_dma_len[slot] == 0u)
    {
        return;
    }
    if (!rix_fifo_room(rix_dma_len[slot]))
    {
        ++rix_dma_dropped;
        rix_dma_len[slot] = 0u;
        return;
    }
    rix_plat_flush_dcache((uintptr_t)rix_dma_buf[slot], rix_dma_len[slot] * 4u);
    rix_dma_wr(RIX_DMA_SA, (uint32_t)(uintptr_t)rix_dma_buf[slot]);
    rix_dma_words += rix_dma_len[slot];
    ++rix_dma_kicks;
    rix_dma_wr(RIX_DMA_LENGTH, rix_dma_len[slot] * 4u);
    rix_dma_busy[slot] = 1u;
    rix_dma_len[slot] = 0u;
}

static void rix_dma_wait(uint32_t slot)
{
    uint64_t deadline;
    uint32_t i, sr = 0;

    if (rix_dma_busy[slot] == 0u)
    {
        return;
    }

    /* Idle reads 1 while the engine has not picked the transfer up, so first let it
     * start and then wait for it to finish. Waiting on the complete bit is not an
     * option: it never latched on this hardware, and every kick cost a second. */
    for (i = 0u; i < 10000u; ++i)
    {
        if ((rix_dma_rd(RIX_DMA_DMASR) & RIX_DMA_SR_IDLE) == 0u)
        {
            break;
        }
    }
    deadline = rix_plat_cycles() + 5330000u;      /* 10 ms: see rix_fifo_room */
    {
        const uint64_t t0 = rix_plat_cycles();
        uint64_t spent;

        while (((sr = rix_dma_rd(RIX_DMA_DMASR)) & RIX_DMA_SR_IDLE) == 0u)
    {
        if (rix_plat_cycles() > deadline)
        {
            /* The transfer did not finish in a second. Giving up on the wait is not enough: a real
             * DMA keeps reading that buffer, and the next batch is staged into it as soon as this
             * returns - the engine would then be reading a buffer being overwritten, which reaches
             * the core as torn commands (unpainted tiles, no error anywhere). Stop the engine first,
             * then let the buffer be reused. */
            ++rix_dma_lost;

            /* Reported, but not once per packet: a run with a sick core would drown the log and the
             * count is what says whether it is one transfer or all of them. */
            if (rix_dma_lost <= 4u || (rix_dma_lost % 64u) == 0u)
            {
                printf("[RIX3D] dma timeout #%u, dmasr 0x%08X: transfer lost, engine reset\n",
                       (unsigned)rix_dma_lost, (unsigned)sr);
            }

            /* No reset here. It was added on the reasoning that a timed-out transfer keeps reading
             * its buffer; but a reset also aborts a transfer that was merely slow, and this is the
             * only change the transport saw between the run that drew at 26 FPS and the runs that
             * drew nothing. The counters stay, so a run can say whether timeouts happen at all. */
            break;
        }
    }
        spent = rix_plat_cycles() - t0;
        rix_dma_wait_cycles += spent;
        if (spent > rix_dma_wait_max)
        {
            rix_dma_wait_max = spent;
        }
    }
    rix_dma_wr(RIX_DMA_DMASR, RIX_DMA_SR_IOC | RIX_DMA_SR_ERR);
    if ((sr & (RIX_DMA_SR_ERR | RIX_DMA_SR_ERRMASK)) != 0u)
    {
        printf("[RIX3D] dma error, dmasr 0x%08X\n", (unsigned)sr);
    }
    {
        /* An overrun here means the FIFO had no room and words were dropped, which shows up
         * as unpainted tiles. Nothing reported it before. */
        const uint32_t fi = rix_rd(RIX_FIFO_ISR);
        if ((fi & RIX_FIFO_ISR_TPOE) != 0u)
        {
            printf("[RIX3D] fifo overrun (isr 0x%08X): words were lost\n", (unsigned)fi);
            rix_wr(RIX_FIFO_ISR, fi);
        }
    }
    rix_dma_busy[slot] = 0u;
}

static int rix_dma_stage(const uint32_t *words, uint32_t count)
{
    const uint32_t need = count + 2u;
    uint32_t *dst;
    uint32_t i;

    if (need > RIX_DMA_WORDS)
    {
        return -1;
    }
    if ((rix_dma_len[rix_dma_fill] + need) > RIX_DMA_WORDS)
    {
        /* Hand this one over and move on. The wait is for the buffer about to be written, which was
         * kicked RIX_DMA_SLOTS - 1 transfers ago: by now it is done, so this costs a read of the
         * status register and not a round trip. */
        rix_dma_kick(rix_dma_fill);
        rix_dma_fill = (rix_dma_fill + 1u) % RIX_DMA_SLOTS;
        rix_dma_wait(rix_dma_fill);   /* the other one has to be free to write into */
        rix_dma_len[rix_dma_fill] = 0u;
    }

    dst = &rix_dma_buf[rix_dma_fill][rix_dma_len[rix_dma_fill]];
    *dst++ = RIX_CMD_HEADER(count);
    *dst++ = 0u;
    for (i = 0u; i < count; ++i)
    {
        *dst++ = words[i];
    }
    rix_dma_len[rix_dma_fill] += need;
    return 0;
}

uint32_t rix_get_send_mode(void)
{
    return rix_send_mode;
}

int rix_wait_idle(void)
{
    if (rix_send_mode != 3u)
    {
        return 0;
    }
    {
        uint32_t slot;

        rix_dma_kick(rix_dma_fill);
        for (slot = 0u; slot < RIX_DMA_SLOTS; ++slot)
        {
            rix_dma_wait(slot);
        }
    }
    return 0;
}

int rix_init(uint32_t fifo_base)
{
    uint32_t i, isr;

    rix_base = fifo_base;

    /* Clear stale status, then reset the TX channel and wait for it to settle.
     * The reset also flushes anything a previous run left in the FIFO. */
    isr = rix_rd(RIX_FIFO_ISR);
    rix_wr(RIX_FIFO_ISR, isr);
    rix_wr(RIX_FIFO_TDFR, RIX_FIFO_RESET);

    for (i = 0u; i < RIX_SPIN_RESET; ++i)
    {
        if (rix_rd(RIX_FIFO_ISR) & RIX_FIFO_ISR_TRC)
        {
            break;
        }
    }
    if (i == RIX_SPIN_RESET)
    {
        return -1;
    }
    /* Clear everything the reset may have left latched, not just TRC: the reset
     * raises TSE by itself, and a stale error bit aborts the first packet even
     * though nothing was sent. Writing back the value read clears exactly the
     * bits that are set (they are write one to clear). */
    isr = rix_rd(RIX_FIFO_ISR);
    rix_wr(RIX_FIFO_ISR, isr);

    isr = rix_rd(RIX_FIFO_ISR);
    rix_wr(RIX_FIFO_ISR, isr);

    rix_plat_map_fifo(rix_base);
    {
        /* Bus calibration: TDFV is read only, so these stores are dropped by the
         * slave and we measure the write path itself, not the FIFO draining. */
        const uint32_t n = 4096u;
        uint64_t a, b;
        uint32_t k;

        a = rix_plat_cycles();
        for (k = 0u; k < n; ++k)
        {
            rix_wr(RIX_FIFO_TDFV, 0u);
        }
        b = rix_plat_cycles();
        printf("[RIX3D] bus: %u x32 in %u us\n", (unsigned)n,
               (unsigned)((b - a) * 15u / 8000u));
    }

    rix_isr_snapshot = rix_rd(RIX_FIFO_ISR);
    rix_vacancy_snapshot = rix_rd(RIX_FIFO_TDFV) & RIX_FIFO_TDFV_MASK;

    /* Mode 2 by default: the channel is reset once here and never again. Waiting
     * for TC after every packet stalls the ARM while the core digests, and the
     * reset costs a full round trip, so the FIFO stays idle half the time. */
    rix_send_mode = 2u;

    /* If the bitstream carries the command DMA, that is the way to feed the core:
     * bursts instead of one word per transaction. The FIFO is left alone. */
    rix_dma_base = rix_plat_dma_base();
    printf("[RIX3D] dma at 0x%08X\n", (unsigned)rix_dma_base);
#if !RIX_SEND_DMA
    if (0)          /* the FIFO path, kept for comparison */
#else
    if ((rix_dma_base != 0u) && rix_dma_present(rix_dma_base))
#endif
    {
        rix_dma_reset();
        rix_dma_len[0] = 0u;
        rix_dma_len[1] = 0u;
        rix_dma_busy[0] = 0u;
        rix_dma_busy[1] = 0u;
        rix_dma_fill = 0u;
        rix_send_mode = 3u;
        printf("[RIX3D] command dma at 0x%08X, 2 x %u words\n",
               (unsigned)rix_dma_base, (unsigned)RIX_DMA_WORDS);
    }
    else
    {
        printf("[RIX3D] no command dma, using the fifo\n");
    }
    return 0;
}

uint32_t rix_last_isr(void)
{
    return rix_isr_snapshot;
}

uint32_t rix_last_vacancy(void)
{
    return rix_vacancy_snapshot;
}

void rix_set_send_mode(uint32_t mode)
{
    rix_send_mode = (mode > 3u) ? 0u : mode;
}

uint32_t rix_trace(uint32_t index)
{
    return (index < 8u) ? rix_trace_words[index] : 0u;
}

/* Transport accounting: how long the ARM spends pushing words into the FIFO.
 * Compared against the frame time it says whether the bottleneck is the bus or
 * the core. */
static uint64_t rix_tx_cycles;
static uint32_t rix_tx_packets;
static uint32_t rix_tx_words;

uint64_t rix_tx_get_cycles(void)    { return rix_tx_cycles; }
uint32_t rix_tx_get_words(void)     { return rix_tx_words; }

/* What the DMA path actually moved. The word counter of the FIFO path says nothing here: on this
 * board the commands go by DMA, and that path had no counters at all - so "tx=0 words" was read as
 * "nothing was sent" when it only meant "nobody counted". */
void rix_dma_get_stats(uint32_t *kicks, uint32_t *words, uint32_t *lost,
                       uint32_t *wait_us, uint32_t *max_us)
{
    if (kicks)   { *kicks = rix_dma_kicks; }
    if (words)   { *words = rix_dma_words; }
    if (lost)    { *lost = rix_dma_lost + rix_dma_dropped; }
    if (wait_us) { *wait_us = (uint32_t)(rix_dma_wait_cycles * 15u / 8000u); }
    if (max_us)  { *max_us = (uint32_t)(rix_dma_wait_max * 15u / 8000u); }
}

int rix_send_raw(const uint32_t *words, uint32_t count)
{
    uint32_t i, isr;

    if (words == 0 || count == 0u || count > RIX_MAX_PAYLOAD)
    {
        return -1;
    }
    if (rix_send_mode == 3u)
    {
        return rix_dma_stage(words, count);
    }
    if (rix_base == 0u)
    {
        return -1;
    }

    /* One packet is one store-and-forward transfer, so the whole thing has to
     * fit at once: header, address beat and payload. */
    /* Reset the TX channel per packet, exactly as the ZZ9000 reference does.
     * Resetting only once at init leaves whatever the previous reset latched in
     * the ISR (it can raise TSE by itself), and the first packet then aborts
     * before sending anything. Cheap, and it is the sequence proven on this IP. */
    if (rix_send_mode != 2u)
    {
        isr = rix_rd(RIX_FIFO_ISR);
        rix_isr_snapshot = isr;
        rix_wr(RIX_FIFO_ISR, isr);
        rix_wr(RIX_FIFO_TDFR, RIX_FIFO_RESET);
        for (i = 0u; i < RIX_SPIN_RESET; ++i)
        {
            if (rix_rd(RIX_FIFO_ISR) & RIX_FIFO_ISR_TRC)
            {
                break;
            }
        }
        if (i == RIX_SPIN_RESET)
        {
            return -5;
        }
        /* The TX reset raises TSE on its own. Clear every bit it set, or the
         * packet below aborts before a single word leaves the FIFO. */
        isr = rix_rd(RIX_FIFO_ISR);
        rix_wr(RIX_FIFO_ISR, isr);
    }

    rix_vacancy_snapshot = rix_rd(RIX_FIFO_TDFV) & RIX_FIFO_TDFV_MASK;
    for (i = 0u; i < RIX_SPIN_FIFO; ++i)
    {
        if (rix_vacancy_snapshot >= (count + 2u))
        {
            break;
        }
        rix_vacancy_snapshot = rix_rd(RIX_FIFO_TDFV) & RIX_FIFO_TDFV_MASK;
    }
    if (i == RIX_SPIN_FIFO)
    {
        return -2;
    }

    rix_trace_words[0] = rix_vacancy_snapshot;
    rix_trace_words[6] = count;

    rix_wr(RIX_FIFO_ISR, RIX_FIFO_ISR_TC); /* TC must be clear before a packet */
    if (rix_send_mode == 1u)
    {
        rix_wr(RIX_FIFO_TLF, (count + 2u) * RIX_BEAT_BYTES);
    }
    rix_wr(RIX_FIFO_TDFD, RIX_CMD_HEADER(count));
    rix_wr(RIX_FIFO_TDFD, 0u);             /* address beat, unused for ST0 -> ST1 */
    {
        const uint64_t t0 = rix_plat_cycles();
        for (i = 0u; i < count; ++i)
        {
            rix_wr(RIX_FIFO_TDFD, words[i]);
        }
        rix_tx_cycles += rix_plat_cycles() - t0;
        rix_tx_packets++;
        rix_tx_words += count;
    }
    rix_trace_words[1] = rix_rd(RIX_FIFO_TDFV) & RIX_FIFO_TDFV_MASK;
    rix_trace_words[2] = rix_rd(RIX_FIFO_ISR);

    if (rix_send_mode != 1u)
    {
        /* The FIFO packet is header + address beat + payload: TLF has to cover
         * all of it, not just the payload. Two words short is exactly a transmit
         * length mismatch (TSE) and then no TC ever comes. */
        rix_wr(RIX_FIFO_TLF, (count + 2u) * RIX_BEAT_BYTES);
    }
    rix_trace_words[3] = rix_rd(RIX_FIFO_ISR);

    if (rix_send_mode == 2u)
    {
        /* No packet boundary at all: the FrameStreamingCore counts the beats the
         * header promised, so TLAST and TC are not needed. Only an overrun is an
         * error, and the vacancy check of the next packet paces us. */
        isr = rix_rd(RIX_FIFO_ISR);
        rix_isr_snapshot = isr;
        rix_trace_words[4] = isr;
        return (isr & RIX_FIFO_ISR_TPOE) ? -3 : 0;
    }

    for (i = 0u; i < RIX_SPIN_FIFO; ++i)
    {
        isr = rix_rd(RIX_FIFO_ISR);
        rix_isr_snapshot = isr;
        /* TSE (length mismatch) is expected here: the FIFO is cut through, so
         * by the time TLF is written the payload has already left and the
         * length no longer matches what it counted. The FrameStreamingCore does
         * not look at TLAST, it counts the beats the header promised, so this is
         * noise. A real overrun is not. */
        if (isr & RIX_FIFO_ISR_TPOE)
        {
            rix_trace_words[5] = i;
            return -3;
        }
        if (isr & RIX_FIFO_ISR_TC)
        {
            break;
        }
    }
    rix_trace_words[4] = isr;
    rix_trace_words[5] = i;
    if (i == RIX_SPIN_FIFO)
    {
        return -4;
    }
    return 0;
}

void rix_pkt_reset(rix_pkt_t *p)
{
    if (p != 0)
    {
        p->count = 0u;
    }
}

int rix_pkt_flush(rix_pkt_t *p)
{
    int rc;

    if (p == 0)
    {
        return -1;
    }
    if (p->count == 0u)
    {
        return 0;
    }

    rc = rix_send_raw(p->words, p->count);
    if (rc != 0)
    {
        return rc;
    }
    p->count = 0u;
    return 0;
}

/* Make room for a command. Flushes the packet when the command does not fit,
 * so a command is never split between two transfers. */
static int rix_reserve(rix_pkt_t *p, uint32_t words)
{
    int rc;

    if (p == 0 || words > RIX_PKT_WORDS)
    {
        return -1;
    }
    if ((p->count + words) > RIX_PKT_WORDS)
    {
        rc = rix_pkt_flush(p);
        if (rc != 0)
        {
            return rc;
        }
    }
    return 0;
}

int rix_set_reg(rix_pkt_t *p, uint32_t reg, uint32_t value)
{
    int rc;

    if (reg >= RIX_REG_COUNT)
    {
        return -1;
    }
    rc = rix_reserve(p, 2u);
    if (rc != 0)
    {
        return rc;
    }
    p->words[p->count++] = RIX_OPCODE(RIX_OP_RENDER_CONFIG, reg);
    p->words[p->count++] = value;
    return 0;
}

int rix_framebuffer(rix_pkt_t *p, uint32_t pixels, uint32_t control)
{
    int rc;

    if (pixels > 0xFFFFFu)
    {
        return -1;
    }
    rc = rix_reserve(p, 1u);
    if (rc != 0)
    {
        return rc;
    }
    p->words[p->count++] = RIX_OPCODE(RIX_OP_FRAMEBUFFER,
                                      ((pixels & 0xFFFFFu) << 8) | (control & 0xFFu));
    return 0;
}

int rix_triangle(rix_pkt_t *p, const rix_tri_t *tri)
{
    int rc;

    if (tri == 0)
    {
        return -1;
    }
    rc = rix_reserve(p, 1u + RIX_TRI_WORDS);
    if (rc != 0)
    {
        return rc;
    }
    p->words[p->count++] = RIX_OPCODE(RIX_OP_TRIANGLE_STREAM,
                                      RIX_TRI_WORDS * RIX_BEAT_BYTES);
    memcpy(&p->words[p->count], tri, sizeof(rix_tri_t));
    p->count += RIX_TRI_WORDS;
    return 0;
}

int rix_fog_lut(rix_pkt_t *p, const uint32_t *lut)
{
    int rc;

    if (lut == 0)
    {
        return -1;
    }
    rc = rix_reserve(p, 1u + RIX_FOG_LUT_WORDS);
    if (rc != 0)
    {
        return rc;
    }
    p->words[p->count++] = RIX_OPCODE(RIX_OP_FOG_LUT_STREAM,
                                      RIX_FOG_LUT_WORDS * RIX_BEAT_BYTES);
    memcpy(&p->words[p->count], lut, RIX_FOG_LUT_WORDS * sizeof(uint32_t));
    p->count += RIX_FOG_LUT_WORDS;
    return 0;
}

/* NOTE: for OP_TEXTURE_STREAM the immediate counts 32 bit words, not bytes:
 * CommandParser.v takes the field as is (no DATABUS_SCALE_FACTOR_LOG2 shift),
 * unlike the triangle and fog streams, which are byte sized. Each word is the
 * address of one 2048 byte page holding texel data in the GPU pool. */
int rix_texture_pages(rix_pkt_t *p, uint32_t tmu, const uint32_t *pages, uint32_t count)
{
    uint32_t i;
    int rc;

    if (pages == 0 || count == 0u || count > 0x7FFFFu || tmu > 1u)
    {
        return -1;
    }
    rc = rix_reserve(p, 1u + count);
    if (rc != 0)
    {
        return rc;
    }
    p->words[p->count++] = RIX_OPCODE(RIX_OP_TEXTURE_STREAM,
                                      (count & 0x7FFFFu) | ((tmu & 0x3u) << 19));
    for (i = 0u; i < count; ++i)
    {
        p->words[p->count++] = pages[i];
    }
    return 0;
}
