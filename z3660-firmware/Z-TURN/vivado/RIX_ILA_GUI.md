# ILA on the core's AXI master — what to probe when a read path misbehaves

## 0. First probe the command stream, not the memory bus

Start here. It is cheaper (one interface, no address decode to look at) and it answers the
question the firmware just raised: the parser parks on a `TEXTURE_STREAM` in hardware and
does not in simulation, so the words the core really receives are not the ones the encoder
thinks it sends.

1. In `design_1.bd`, find the interface net between `rix_cmd_axis_fix/M_AXIS` and
   `RasterIX_0/s_cmd_axis` (it is the stream coming out of the DMA path).
2. Right click it → **Debug**, accept the `system_ila`, sample depth `8192` (a texture
   packet is around 80 words), clock `FCLK_CLK1`.
3. Trigger: `tvalid == 1` **and** `tdata[31:28] == 4'h5` (the `TEXTURE_STREAM` opcode). If the
   trigger never fires, the header never reaches the core.
4. Read the capture:
   - the header word should be `0x50000040` (64 pages) followed by 64 page addresses;
   - check `tlast` on the last address;
   - check that the words *after* the stream are the clear colour register write
     (`0x10000001`) and the framebuffer command — if they are present in the stream but the
     parser never executes them, the parser is parked on `tmuFinished`, that is, on the page
     reader;
   - if the stream itself is shifted (a page address where a command should be, or the
     header appearing as a payload word), the fault is in the framing between the encoder,
     the DMA and the subset converter.

Only if the stream is clean go on to the memory bus below.

Written for the case the firmware can no longer tell apart: the RasterIX core reads DDR
through one `m_axi` port, the depth path works and the texture page reader comes back with
an error. Everything else has been ruled out by measurement (command encoding against the
author's own driver, descriptor field map against the RTL, IP parameters and block design
against the ZZ9000 reference, `arcache` and burst length both changed with no effect).

**No Tcl: all of these are GUI steps.**

## 1. Add the probe

1. Open `design_1.bd`.
2. Find the interface net between `RasterIX_0/m_axi` and `rix_hp3_interconnect/S00_AXI`
   (in the canvas it is the thick line; its net name is `RasterIX_EF_0_m_axi`).
3. Right click that net → **Debug**. Vivado inserts a `system_ila` and offers the signals to
   probe. Accept.
4. Open the `system_ila` properties and check:
   - **Monitor Type**: `Interface` (it should already be on `m_axi`).
   - **Number of probes**: enough for the signals below.
   - **Sample depth**: `4096` is plenty (a page is 16 bursts).
   - **Clock**: `processing_system7_0/FCLK_CLK1` (the same 100 MHz domain as the core). Vivado
     normally wires `clk` to the probed interface's clock; verify it, a wrong clock makes the
     ILA unusable.
5. Leave `trigger_out`/`data` defaults. Do not touch anything else.

## 2. Signals that answer the question

Read channel, in this order of importance:

| signal | why |
|---|---|
| `arvalid`, `arready` | does a request leave the core at all, and is it accepted |
| `araddr` | the address actually used: it must be the page the firmware sent |
| `arlen`, `arsize` | burst length and size: it should be 15 and 3 with `BEATS = 16`, 0 and 3 with `BEATS = 1` |
| `arid` | transaction id, must be within the 6 bits of the HP port |
| `rvalid`, `rready`, `rlast` | does the response come back and get consumed |
| `rresp` | **the verdict**: `00` ok, `10` SLVERR, `11` DECERR |
| `rdata` | all ones (`FFFF…`) is what a failed read returns |

## 3. Trigger

Simplest reliable trigger: `arvalid == 1` **and** `araddr[31:12] == 0x1E001` (the page the
firmware fills with red in the self test). Depth 4096 catches the whole page load.

If the trigger never fires, that is itself the answer: no request is being made.

## 4. What the capture means

| capture | conclusion | next |
|---|---|---|
| no `arvalid` at all | the stream never reached the reader, or it did not start | `CommandParser` routing, `m_cmd_tmu0_axis_*` |
| `arvalid` with the right `araddr`, `rresp = 00`, `rdata = 0xF800` | DDR reads are fine | the fault is downstream: `TextureBuffer` write, or the sampler's texel address |
| `arvalid` right, `rresp = 11` (DECERR) | the bus rejects the transaction | address decode, `AxATTR`, id width, or burst crossing |
| `arvalid` right, `rresp = 10` (SLVERR) | the slave knows the address and refuses | PS port configuration |
| `arvalid` right, no `rvalid` | response lost | id routing in `RasterIX_EF`'s crossbar |

## 5. Remove it afterwards

Right click the `system_ila` → **Delete**, then `Validate Design` and regenerate. An ILA
left in the design is not harmful but eats area and shows up in the utilizations.

## 6. What has already been excluded (do not re-test)

- `arcache`: changed from `0` to `4'b0011` like the rest of the core — no change.
- burst length vs cache attributes are the only AXI fields that differ from the working
  depth reader; `arsize`, `arburst`, `arprot`, `arlock` are already identical.
- The block design matches the reference: master to `S_AXI_HP3`, the interconnect's
  `M00_AXI` to the HP3 port, `fb_swapped` and `m_cmd_resp_axis_tready` tied to a constant 1,
  a single address segment `HP3_DDR_LOWOCM` at `0x00000000` range 512M covering both the
  framebuffer and the texture pool, everything in the 100 MHz domain of `FCLK_CLK1`.
- The command layer is byte-identical to what RasterIX's own driver emits for the same
  scene, and the descriptor follows the RTL field map (`s`,`t`,`q` at words 30/31/32).
