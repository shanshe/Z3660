# DMA de comandos para RasterIX: pasos en Vivado, a mano

Objetivo: que las ~49 palabras de cada triángulo lleguen al core por ráfagas desde
DDR en vez de una a una por AXI-Lite. Medido en placa: 230 ns por palabra (942 µs
para 4096 stores a un registro de sólo lectura del FIFO) = 4,3 M palabras/s =
88.000 triángulos/s.

## Pasos

1. Abrir Vivado 2023.2 y el proyecto. En *Sources* → `design_1.bd` →
   **Open Block Design**.

2. *Window* → **IP Catalog**. Buscar **AXI Direct Memory Access**. Doble clic.
   Ponerle nombre **`rix_cmd_dma`**. OK.

3. Doble clic en `rix_cmd_dma` → pestaña *IP Configuration*:
   - **Enable Scatter Gather Engine**: desmarcado.
   - **Enable Micro DMA**: desmarcado.
   - **Write Channel**: desmarcado (sólo *Read Channel* marcado).
   - **Memory Map Data Width**: 32.
   - **Stream Data Width**: 32.
   - **Max Burst Size**: 16.
   - **Address Width**: 32.
   - **Allow Unaligned Transfers**: desmarcado.
   OK.

4. Conectar los registros del DMA al maestro libre del interconnect:
   arrastrar de **`interconnect_matrix/M02_AXI`** a **`rix_cmd_dma/S_AXI_LITE`**.
   (`M02` es el único maestro libre; el FIFO de comandos está en `M09`.)

5. Pestaña **Address Editor**: `rix_cmd_dma/S_AXI_LITE/Reg` aparecerá como
   *unmapped*. Clic derecho → **Assign Address** → base **`0x7FC50000`**,
   rango **64K**.

   Al habilitar después `S_AXI_GP1` (paso 6) aparecen **cuatro tramos nuevos sin
   asignar** en el espacio del maestro del DMA: son los que ese puerto esclavo de
   la PS deja alcanzar (DDR, IOP y sus dos puertos maestros), los mismos cuatro
   que tiene ACP. **Sólo hay que asignar uno:**
   - **`DDR_LOWOCM` → offset `0x00000000`, range `1G`**

   Los otros tres (`IOP`, `M_AXI_GP0`, `M_AXI_GP1`) se dejan sin asignar: no dan
   error, sólo aviso, y no se usan. El offset de DDR **tiene que ser 0**: es la
   dirección con la que el DMA ve la memoria, y el firmware le pasa en `MM2S_SA`
   la dirección real de la lista (por ejemplo `0x0894xxxx`, del `.bss` del ARM).

6. Doble clic en **`processing_system7_0`** → *PS-PL Configuration* →
   **AXI Non Secure Enablement** → **GP Slave Interface** → marcar
   **`S AXI GP1`**. Data Width = 32. OK.
   Es el único puerto esclavo de la PS libre (HP0-3 y ACP están ocupados), así que
   el DMA va por aquí y no toca HP3 ni la RTG.

7. **Adaptar el protocolo.** Los puertos de la PS son **AXI3** y el DMA saca
   **AXI4**, así que la conexión directa la rechaza Vivado. En este diseño ya hay
   un `axi_protocol_convert_0` haciendo lo mismo para `M_AXI_GP1`.

   *Opción A, SmartConnect (la más tolerante con anchos e IDs):*
   *Window → IP Catalog* → **AXI SmartConnect** → nombre **`rix_cmd_dma_sc`**,
   con 1 interfaz de esclavo y 1 de maestro. Luego:
   - `rix_cmd_dma/M_AXI_MM2S` → `rix_cmd_dma_sc/S00_AXI`
   - `rix_cmd_dma_sc/M00_AXI` → `processing_system7_0/S_AXI_GP1`
   - `rix_cmd_dma_sc/aclk` → `clock_generation/FCLK_CLK1`
   - `rix_cmd_dma_sc/aresetn` → el `aresetn` periférico

   *Opción B, protocol converter (lo que ya usa el diseño):*
   *IP Catalog* → **AXI Protocol Converter** → nombre **`rix_cmd_dma_pc`**,
   **SI Protocol = AXI4**, **MI Protocol = AXI3**, **Data Width = 32**. Luego:
   - `rix_cmd_dma/M_AXI_MM2S` → `rix_cmd_dma_pc/S_AXI`
   - `rix_cmd_dma_pc/M_AXI` → `processing_system7_0/S_AXI_GP1`
   - `rix_cmd_dma_pc/aclk` → `FCLK_CLK1`, `aresetn` → el periférico

   Si aun así se queja, el mensaje exacto de la consola Tcl dice qué no cuadra:
   casi siempre el **ID Width** del puerto `S_AXI_GP1` de la PS frente al del DMA
   (se ajusta en la PS, en la misma sección *GP Slave Interface*).

8. Relojes, todos al dominio de 100 MHz que ya usa el core:
   - `rix_cmd_dma/s_axi_lite_aclk` → `clock_generation/FCLK_CLK1`
   - `rix_cmd_dma/m_axi_mm2s_aclk` → `clock_generation/FCLK_CLK1`
   - `processing_system7_0/S_AXI_GP1_ACLK` → `clock_generation/FCLK_CLK1`

9. Reset: **`rix_cmd_dma/axi_resetn`** → el mismo `aresetn` periférico que
   alimenta `rix_cmd_fifo/s_axi_aresetn`.

10. **Desenchufar el FIFO del core**: seleccionar el cable
    `rix_cmd_fifo/AXI_STR_TXD` → `RasterIX_0/s_cmd_axis` y borrarlo (Supr), o clic
    derecho sobre `s_cmd_axis` del core → *Disconnect*.
    El bloque FIFO **no se borra**: se queda con sus registros, sólo pierde la
    salida de stream. Volver atrás son dos conexiones.

11. **Adaptar el stream y conectar.** La entrada de comandos del core está
    declarada como AXIS **sin `tkeep`** (`HAS_TKEEP = 0`: sólo `tdata`, `tlast`,
    `tvalid`, `tready`), y el `M_AXIS_MM2S` del DMA **siempre lleva `tkeep`**, así
    que la conexión directa la rechaza Vivado.

    *IP Catalog* → **AXI4-Stream Subset Converter** → nombre
    **`rix_cmd_axis_fix`**. Configurarlo:
    - TDATA Width = **4 bytes**
    - **TKEEP: quitado** (Removed)
    - TSTRB: quitado
    - TLAST: **presente** (Passed)
    - TDEST / TID / TUSER: 0

    Y conectar:
    - `rix_cmd_dma/M_AXIS_MM2S` → `rix_cmd_axis_fix/S_AXIS`
    - `rix_cmd_axis_fix/M_AXIS` → `RasterIX_0/s_cmd_axis`
    - `rix_cmd_axis_fix/aclk` → `clock_generation/FCLK_CLK1`
    - `rix_cmd_axis_fix/aresetn` → el `aresetn` periférico

    Quitar `tkeep` no cambia nada para el core: siempre consume palabras de 32
    bits completas, y el DMA usa `tkeep` sólo para el último beat de una
    transferencia que no acaba en frontera de palabra.

12. `rix_cmd_dma/mm2s_introut`: **sin conectar** (el firmware consulta el
    registro de estado, no usa interrupciones).

13. **Tools → Validate Design**. Si falla con
    `BD 41-1075 ... video_formatter_0 ... 0x7FC2_0000`: al añadir un esclavo al
    interconnect, Vivado re-elabora el bloque y `M03` pierde su protocolo. Arreglo:
    borrar y **rehacer `interconnect_matrix/M03_AXI` → `audio_video_engine/S_AXI`**,
    y validar otra vez. Debe quedar `video_formatter_0` en `0x7FC20000` con 64K.

14. **Ctrl+S** (guardar el block design).

15. *Generate Output Products* si lo pide; regenerar el wrapper si cambia.

16. Synthesis → Implementation → **Generate Bitstream**.
    Utilización actual: 34.631 LUT de 53.200 (65 %). El `axi_dma` más la
    decodificación son unos pocos miles: cabe, pero mira el informe.

## Lo que el firmware espera

- Registros del DMA en **`0x7FC50000`**: `0x00` DMACR, `0x04` DMASR, `0x18`
  MM2S_SA (dónde está la lista), `0x28` MM2S_LENGTH (bytes).
- Detecta el DMA leyendo `0x7FC50004`: si vale `0x1` (halted) está presente; si
  vale `0` o `0xFFFFFFFF` no está y sigue usando el FIFO. Así el mismo firmware
  vale para los dos bitstreams.
- La lista lleva la misma cabecera que antes (`0x9000_0000 | bytes`), el beat de
  dirección a cero y el payload, igual que lo escribía el FIFO.
