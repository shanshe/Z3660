# RasterIX (hardware 3D rasterizer) — vendored RTL

Third-party RTL used by the Z3660 block design to get hardware 3D acceleration.
Imported from the XACP-ZZ9000 firmware release, which is the first board integration
of RasterIX on a Zynq XC7Z020.

## Provenance

| | |
|---|---|
| Source repo | https://github.com/Xanxi-Amiga/XACP-ZZ9000 |
| Tag / commit | `XX19d-RIX` / `e1ada31` |
| Path in that repo | `firmware/source/XX19d-RIX/fpga/RasterIX_G1/RasterIX/rtl/` |
| Upstream project | https://github.com/ToNi3141/RasterIX (RasterIX by ToNi3141) |
| Imported | 2026-10-29 |

Path layout kept (flattened where upstream had build-only directories):

```
RasterIX/      48 .v + 3 .vh   renderer and integration RTL (XACP generation "G1")
Float/          9 .v           floating point helpers
3rdParty/       2 .v           sfifo.v, skidbuffer.v  (MIT, ZipCPU)
3rdParty/verilog-axi/  11 .v   axi_crossbar/adapter/register (MIT, Alex Forencich)
3rdParty/verilog-axis/ 1 .v    axis_broadcast (MIT, Alex Forencich)
```

`RasterIX/*.vh` are **include files** (`PixelUtil.vh`, `RasterizerCommands.vh`,
`RegisterAndDescriptorDefines.vh`): the project must have this directory in
`include_dirs` of the `sources_1` fileset. `add_rasterix.tcl` does it.

## What was deliberately not imported (18 files)

The internal-framebuffer variant and leftovers are not needed for the EF configuration
we instantiate:

`RasterIX.v`, `RasterIX_IF.v`, `RasterIXCoreIF.v`, `InternalFramebuffer*.v` (5),
`InternalFramebufferScissorFunc.vh`, `DualPortRam.v`, `AxisToAxiAdapter.v`,
`AxisToAxiCrossbar.v`, `axi_ram.v`, `axis_adapter.v`, `axis_mux.v`,
`FloatFastRecip.v`, `FloatSub.v`, `XRecip.v`.

Note we instantiate **`RasterIX_EF`** directly (not the `RasterIX` wrapper), so the
IF branch never has to exist. If the wrapper is ever wanted, `RasterIX.v` and the IF
files must be restored.

## Dependency on Xilinx primitives

`RasterIX/TrueDualPortRam.v` instantiates the XPM macro `xpm_memory_tdpram`, which
ships with Vivado (no extra file to add). A plain `iverilog` elaboration reports it
as an unknown module; that is expected and does not happen in Vivado.

## Licensing

* `RasterIX/` and `Float/` : **GPL-3.0-or-later** (headers kept intact, do not strip).
* `3rdParty/` : MIT (per-file headers).

The Z3660 firmware and RTL are GPL-3.0 too, so the licenses are compatible, but the
GPL notice of RasterIX must be preserved in redistributed bitstreams/sources.

## Updating

Re-run the dependency closure from `RasterIX_EF` instead of copying the whole `rtl/`
directory, and check the new defaults of the parameters against the ones set in
`add_rasterix.tcl` (they were taken from the ZZ9000 `.xci`, which is authoritative
for the configuration that has actually been built and run).
