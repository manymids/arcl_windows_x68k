# X68030 Serenity Detailed Specification
## (ARM Musashi 68030 emulation + FPGA video/sound & extended rendering engines)

[日本語版](X68030_Serenity_Spec.md)

- **Project name**: **X68030 Serenity**
- **Document version**: 2.0.0 (2026-10-25)
- **Target hardware**: Terasic DE1-SoC (Cyclone V SX SoC **5CSEMA5F31C6**: 32,070 ALM / 397 M10K blocks (3,970 Kbit) / 87 DSP blocks / HPS: Dual Cortex-A9 @ 800MHz + 1GB DDR3 / FPGA-side SDRAM 64MB 16bit)
- **Reference implementation**: `px68k-libretro`'s native sprite engine (`0xEB7000`) and native 3D engine (N3D, `0xEB5000`)
- **Individual detailed specifications**:
  - Sprite engine: [Sylvia_Sprite_Engine_Spec.en.md](Sylvia_Sprite_Engine_Spec.en.md)
  - Native 3D engine (N3D-compatible): [Olivia_Polygon_Engine_Spec.en.md](Olivia_Polygon_Engine_Spec.en.md)

> [!NOTE] **How to read this document**
> This document describes the current specification. Notes marked "(proposal)", "(estimate)", or "(needs measurement)" are estimates or design proposals made before hardware implementation.

---

## 1. System overview and overall architecture

X68030 Serenity is a hybrid retro workstation based on behavior equivalent to an **X68030 (MC68030 @ 25MHz)**, realizing the **"scaling/rotation-capable native sprite engine (Sylvia)"** and **"Native 3D (N3D) = Olivia"** implemented in `px68k-libretro`, split across ARM and FPGA.

### 1.1 Division of responsibilities (heterogeneous computing)

Devices that are tightly coupled to the CPU and whose timing is determined by software are placed on the ARM side; devices that require real-time generation of video/audio or large-scale per-pixel processing are placed on the FPGA side.

```mermaid
flowchart TB
    subgraph HPS ["ARM HPS (Cortex-A9 x2, 800MHz)"]
        CPU["Musashi MC68030 (virtual 25MHz)"]
        ARMDEV["ARM-side emulated devices: MFP / DMAC / FDC / SCSI / RTC / SRAM / SCC / IOI / system port"]
        NEXT["Extended MMIO emulation: 0xEB5000 Olivia (N3D, geometry processing) / 0xEB7000 Sylvia"]
        DDR3["DDR3 1GB: 12MB main RAM / Olivia polygon lists / Sylvia texture pool / frame buffer / GVRAM & TVRAM shadows"]
    end

    LW["LW H2F bridge (32bit): registers/commands"]
    H2F["H2F bridge: GVRAM/TVRAM/PCG writes (posted)"]
    F2S["F2SDRAM port: FPGA access to DDR3"]

    subgraph FPGA ["FPGA (Cyclone V, 32k ALM)"]
        subgraph STD ["Standard X68000 video/sound"]
            CRTC["CRTC / video controller / standard sprites & BG"]
            VRAM["GVRAM 512KB / TVRAM 512KB / PCG (FPGA-side SDRAM 64MB)"]
            SND["YM2151 (OPM) / MSM6258 (ADPCM)"]
        end
        subgraph EXT ["Extended rendering engines"]
            CAP["Video capture (native scan → DDR3 FB)"]
            OLV["Olivia (N3D): polygon rasterizer"]
            SYL["Sylvia: sprite band renderer"]
            SCL["Frame compositing / scanout / scaler → VGA"]
        end
    end

    CPU --> ARMDEV
    CPU --> NEXT
    CPU --> DDR3
    ARMDEV --> LW
    NEXT --> LW
    CPU --> H2F
    LW --> CRTC
    LW --> SND
    LW --> OLV
    LW --> SYL
    H2F --> VRAM
    VRAM --> CRTC
    CRTC --> CAP
    CAP --> F2S
    OLV --> F2S
    SYL --> F2S
    F2S --> DDR3
    F2S --> SCL
```

| Side | Devices handled | Rationale for placement |
| :--- | :--- | :--- |
| **ARM (software)** | MC68030 (Musashi), MFP (MC68901), DMAC (HD63450), FDC, SCSI (MB89352), RTC, SRAM, SCC (mouse), I/O controller, extended MMIO (interpreting Sylvia/Olivia registers and issuing commands) | Runs synchronously with CPU instruction execution, handles main RAM (DDR3) directly, treats disk images (.HDS/.XDF) as Linux files |
| **FPGA (hardware)** | CRTC, video controller (palette/priority), standard sprites/BG, TVRAM/PCG, OPM, ADPCM, video capture/frame compositing/scaler, Sylvia, **Olivia (N3D rasterizer, proposal)** | Needs real-time per-dot processing, large-scale per-pixel processing, and high memory bandwidth |

#### Boundaries of extended rendering functionality

| Function | Handled by | Notes |
| :--- | :--- | :--- |
| Game logic / assembling draw lists | CPU (MC68030) | Application software |
| **3D rendering** (model transform, clipping, shading, rasterization) | **Olivia (N3D)**: geometry on ARM, rasterization on FPGA (proposal) | The CPU only passes the RAM addresses of the model and draw list |
| Sprites (scale/rotate/blend) | FPGA (Sylvia) | Matrix computation and Z-sorting are done on ARM |
| Coordination with the CPU | ARM → FPGA | The 68k passes the addresses of arrays in RAM (models, draw lists, sprite images) to the MMIO; ARM interprets them and forwards them to the FPGA |

> [!NOTE]
> The DMAC is placed on the ARM side because it transfers data between main RAM (ARM-side DDR3) and ADPCM/FDC/SCSI. Data is fed to ADPCM via posted writes from ARM into an FPGA-internal FIFO (at roughly 15.6kHz/2 bytes per sample, which is well within bandwidth limits).

### 1.2 HPS–FPGA interface

| Interface | Purpose | Notes |
| :--- | :--- | :--- |
| **Lightweight HPS-to-FPGA (32bit)** | CRTC/VC/OPM/ADPCM registers, Sylvia/Olivia internal CSRs | ARM physical address `0xFF200000-0xFF3FFFFF` (2MB). A separate address space from 68k addresses |
| **HPS-to-FPGA (32/64/128bit)** | Writes to GVRAM/TVRAM/PCG | ARM physical address `0xC0000000-`. Writes are posted (the CPU barely waits) |
| **FPGA-to-SDRAM (F2SDRAM)** | Frame buffer, Olivia polygon lists, Sylvia textures/descriptors | DDR3 region reserved via Linux `reserved-memory`. Mapped from ARM as Normal Non-cacheable |
| **FPGA-to-HPS interrupt (optional)** | VSYNC/raster interrupt notification | This specification uses polling in principle (see §5 issue ⑥) |

---

## 2. Memory map and address space (as seen from the 68030)

This is the mapping of the X68030's 24-bit address space (`0x000000-0xFFFFFF`). All addresses as seen from the 68k are interpreted by Musashi's memory handlers and routed to the "owning side."

| Address range | Size | Function | Owning side | Notes |
| :--- | :--- | :--- | :--- | :--- |
| `0x000000 - 0xBFFFFF` | 12 MB | **Main RAM** | ARM (DDR3, cache enabled) | ARM local access (fastest path). Olivia (N3D) model and draw-list data are read directly from here by ARM |
| `0xC00000 - 0xDFFFFF` | 2 MB space (actual 512KB) | **Graphic VRAM (GVRAM)** | FPGA (SDRAM) + ARM shadow | 16-color: 4 pages × 512KB space; 256-color: 2 pages; 65536-color: `0xC00000-0xC7FFFF` |
| `0xE00000 - 0xE7FFFF` | 512 KB | **Text VRAM (TVRAM)** | FPGA (SDRAM) + ARM shadow | 128KB × 4 planes. Too large to implement in BRAM |
| `0xE80000 - 0xE81FFF` | 8 KB | CRTC | FPGA | Text raster-copy and graphics fast-clear rewrite VRAM on the FPGA side (ARM applies the same operation to its shadow) |
| `0xE82000 - 0xE83FFF` | 8 KB | Video controller (palette `0xE82000-`) | FPGA | |
| `0xE84000 - 0xE85FFF` | 8 KB | DMAC (HD63450) | ARM | |
| `0xE86000 - 0xE87FFF` | 8 KB | Area set | ARM | |
| `0xE88000 - 0xE89FFF` | 8 KB | MFP (MC68901) | ARM | VDISP/HSYNC/CIRQ/OPM IRQ are polled from FPGA status |
| `0xE8A000 - 0xE8BFFF` | 8 KB | RTC (RP5C15) | ARM | |
| `0xE8C000 - 0xE8FFFF` | 16 KB | Printer / system port | ARM | |
| `0xE90000 - 0xE91FFF` | 8 KB | OPM (YM2151) | FPGA | |
| `0xE92000 - 0xE93FFF` | 8 KB | ADPCM (MSM6258V) | FPGA | |
| `0xE94000 - 0xE95FFF` | 8 KB | FDC | ARM | .XDF/.DIM images |
| `0xE96000 - 0xE97FFF` | 8 KB | HDD interface (**built-in SCSI: `0xE96020-0xE9603F`**) | ARM | X68030 built-in SCSI (MB89352). .HDS images |
| `0xE98000 - 0xE9FFFF` | 32 KB | SCC / PPI (joystick) / I/O controller | ARM | |
| `0xEA0000 - 0xEAFFFF` | 64 KB | Extended I/O (external SCSI board, etc.) | — | Unused in this specification |
| `0xEB0000 - 0xEB07FF` | 2 KB | Standard sprite / BG registers | FPGA | |
| `0xEB5000 - 0xEB5FFF` | 4 KB | **[Extension] Native 3D (Olivia)** | Interpreted/geometry-processed by ARM → rasterized by FPGA (proposal) | `px68k-libretro` extension (N3D) |
| `0xEB6000 - 0xEB6FFF` | 4 KB | (unused) | — | Native Grp region. Not implemented in Serenity |
| `0xEB7000 - 0xEB7FFF` | 4 KB | **[Extension] Native Sprite (Sylvia)** | Interpreted by ARM → FPGA | `px68k-libretro` extension |
| `0xEB8000 - 0xEBFFFF` | 32 KB | PCG / BG data | FPGA | |
| `0xED0000 - 0xED3FFF` | 16 KB | SRAM (battery-backed) | ARM | Persisted to a file |
| `0xF00000 - 0xFBFFFF` | 768 KB | CGROM | ARM + FPGA | Fonts for text display are also placed on the FPGA side as needed |
| `0xFC0000 - 0xFDFFFF` | 128 KB | Built-in SCSI IPL ROM (`ROM30.DAT`) | ARM | |
| `0xFE0000 - 0xFFFFFF` | 128 KB | IPL ROM (`IPLROM30.DAT`) | ARM | |

> [!WARNING] **Compatibility of the extended MMIO region**
> `0xEB5000`/`0xEB7000` are unused parts of the sprite controller region (`0xEB0000-0xEB7FFF`) on real hardware. They are an emulator-specific extension; the chance of real software touching this region is low but not zero. The ARM side should allow the extension to be enabled/disabled.
> Responses for addresses `0x01000000` and above (bus error/mirroring/high memory) are implemented on the Musashi side to match real X68030 behavior.

---

## 3. CPU subsystem specification (ARM HPS side)

* **Emulator core**: `Musashi` (68030 mode, PMMU-capable build)
  * Musashi's PMMU/FPU implementation is partial. Compatibility with software that uses the MC68882 (an optional FPU for the X68030) needs separate verification. Instruction/data cache timing (256 bytes each) is not modeled.
* **Execution environment**: Primarily Linux (with CPU1 dedicated via `isolcpus` and run under `SCHED_FIFO`); if latency requirements cannot be met, CPU1 is run bare-metal (AMP).
* **Speed synchronization (virtual 25MHz)**:
  * Maintains a **virtual clock** that accumulates Musashi's consumed cycle count, and throttles it by matching against the FPGA's scanline counter (HSYNC) on a **per-scanline basis (about 32µs at 31kHz)**. Strict real-time 25MHz synchronization at the instruction level is neither possible nor necessary.
  * MC68030 bus cycles take a minimum of 2 clocks (synchronous, STERM) or 3 clocks (asynchronous, DSACK), unlike the 68000's 4 clocks. Main RAM access wait states are simulated by adding cycles to match real X68030 values.
* **Access to FPGA-side devices**:
  * There is no physical-bus DTACK/DSACK handshake. The ARM core itself stalls while ARM reads the LW bridge (on the order of a few hundred ns to 1µs; to be measured in Phase 0).
* **VRAM uses a shadow scheme (GVRAM / TVRAM)**: the actual data lives in FPGA-side SDRAM, with a read-side shadow kept in ARM-side DDR3.
  * **Reads**: served from the shadow. Since the shadow is ordinary ARM memory (cache enabled), reads are about as fast as main RAM.
  * **Writes**: the shadow is updated, and the same value is posted-written to the H2F bridge to reflect it in the FPGA's SDRAM (the CPU barely waits).
  * **Operations where the FPGA side rewrites VRAM** (CRTC text raster-copy, graphics fast-clear) have the same operation applied to the shadow on the ARM side as well. Since both are copy/clear operations specifying a range and plane, the ARM-side implementation is simple.
* **SCSI boot environment**:
  * Integrates the proven SCSI `.HDS` image mount logic from `px68k-libretro` ([spc030.c](px68k-libretro/x68k/spc030.c)) into the ARM side, supporting SCSI boot from `IPLROM30.DAT` + `ROM30.DAT`.

---

## 4. Extended graphics circuit specification (FPGA side)

Based on `px68k-libretro`'s [native_sprite_io.c](px68k-libretro/x68k/native_sprite_io.c) (Sylvia) and [native_3d_io.c](px68k-libretro/x68k/native_3d_io.c) (Olivia), **the meaning of registers as seen from the 68k is identical to `px68k-libretro`**. Register interpretation is performed by the ARM-side emulator, which delegates the actual rendering work to the FPGA.

### 4.1 Extended sprite engine "Sylvia" MMIO register map (`0xEB7000 - 0xEB7FFF`)

> [!NOTE] **Number of sprite slots (256, same as px68k)**
> There are **256 slots (IDs 0–255)** and a **256-entry** draw queue (`MAX_SPRITES 256` in [native_sprite_io.c](px68k-libretro/x68k/native_sprite_io.c)).
> Slot management is done by ARM, and the FPGA only processes draw descriptors, so the number of slots does not affect the FPGA circuit. As with px68k, textures are allocated at their actual size (width × height × 2 bytes) from the DDR3 texture pool (see Sylvia spec §4.1.1).

| Offset | Size | Register name | Function/specification |
| :--- | :--- | :--- | :--- |
| `0x000` | 8bit | **CONTROL** | bit0: create, bit1: delete, bit2: update data, bit3: enqueue draw, bit4: clear all, bit5: flush queue, bit6: present frame (CTRL_PRESENT). When multiple bits are set simultaneously, processing order is create→delete→update→draw→present→flush→clear-all |
| `0x002` | 8bit | **SPRITE_ID** | Sprite number (0–255) |
| `0x004` | 16bit | **X_POS** | Signed 16-bit. The position such that `(CENTER_X, CENTER_Y)` on the bitmap lands at screen position `(X_POS+CENTER_X, Y_POS+CENTER_Y)` |
| `0x006` | 16bit | **Y_POS** | Same as above |
| `0x008` | 16bit | **SCALE_X** | Fixed-point 8.8 (`0x0100` = 1.0). `0x0000` is treated as 1.0 |
| `0x00A` | 16bit | **SCALE_Y** | Same as above |
| `0x00C` | 16bit | **ANGLE** | Clockwise. px68k uses `angle × 2π / 65535` (`0xFFFF` = 360°). ARM computes the matrix using the same float arithmetic as px68k |
| `0x00E` | 16bit | **CENTER_X** | X center of rotation/scaling (local coordinates within the sprite) |
| `0x010` | 16bit | **CENTER_Y** | Same as above, Y |
| `0x012` | 8bit | **FLAGS** | bit0: X flip, bit1: Y flip, bit2: draw enable (if 0, DRAW is ignored) |
| `0x014` | 8bit | **ALPHA** | 0 = fully transparent to 255 = fully opaque (**note: reset value is 0 = invisible**) |
| `0x016` | 16bit | **COLOR_MOD** | Reserved (unimplemented in px68k; color does not change even for values other than `0xFFFF`) |
| `0x018` | 24bit | **DATA_ADDR** | Main-RAM address of the source texture data (valid only for `< 0xC00000`; big-endian RGB565 array) |
| `0x01C` | 16bit | **DATA_WIDTH** | Width 1–512 |
| `0x01E` | 16bit | **DATA_HEIGHT**| Height 1–512 |
| `0x020` | 16bit | **TRANSPARENT**| Transparent color key (RGB565; `0x0000` is also valid as a key). Set on the slot at CREATE time |
| `0x024` | 16bit | **Z_ORDER** | Larger values are drawn in front (drawn in ascending order; ties keep registration order) |
| `0x028` | 8bit | **LAYER_PRI** | Reserved (kept but unused in px68k) |
| `0x02A` | 8bit | **BLEND_MODE** | `0`: normal alpha, `1`: additive, `2`: subtractive, `3`: multiplicative |
| `0x02C` | 8bit | **STATUS** | Read-only. bit0: the last CREATEd slot exists, bit1: Sylvia is currently rendering (FPGA extension) |

> [!NOTE] **Anchor coordinate system**
> To place the sprite so that its center lands at screen coordinates `(x, y)`, specify `X_POS = x - CENTER_X`, `Y_POS = y - CENTER_Y`. See [Sylvia_Sprite_Engine_Spec.en.md](Sylvia_Sprite_Engine_Spec.en.md) for details.

### 4.2 Inverse affine transform (the "Sylvia" core)

px68k's forward matrix is $M = \begin{pmatrix} \cos\theta \cdot S_x \cdot F_x & -\sin\theta \cdot S_x \cdot F_x \\ \sin\theta \cdot S_y \cdot F_y & \cos\theta \cdot S_y \cdot F_y \end{pmatrix}$ (where $F_x, F_y = \pm 1$ represent flipping). Since $\det M = S_x S_y F_x F_y$, the inverse matrix (without flipping) is as follows.

$$\begin{pmatrix} U \\ V \end{pmatrix} = \begin{pmatrix} \frac{\cos\theta}{S_x} & \frac{\sin\theta}{S_y} \\ -\frac{\sin\theta}{S_x} & \frac{\cos\theta}{S_y} \end{pmatrix} \begin{pmatrix} X_{scr} - X_{pos} - C_x \\ Y_{scr} - Y_{pos} - C_y \end{pmatrix} + \begin{pmatrix} C_x \\ C_y \end{pmatrix}$$

When flipping is present, multiply the first column by $F_x$ and the second column by $F_y$. The four matrix elements (A, B, C, D) are computed **once by ARM per sprite** and stored in the descriptor; the FPGA updates $(U, V)$ during scanning using **addition only (DDA)** (for each +1 step in X, $U \mathrel{+}= A, V \mathrel{+}= C$; the starting value for each line, $U_0 + B \cdot row$, is computed with a single multiplication).

### 4.3 Native 3D engine "Olivia" (N3D-compatible, `0xEB5000 - 0xEB5FFF`)

Olivia provides the same programming model as `px68k-libretro`'s **N3D (native 3D extension)**. The behavior as seen from the 68k (registers, commands, data formats, and frame handling) is identical to N3D; details, along with the corresponding source locations, are given in Part 1 of [Olivia_Polygon_Engine_Spec.en.md](Olivia_Polygon_Engine_Spec.en.md).

- **Approach**: The 68k registers models (vertices and faces), and once per frame places an array of draw items ("model number + rotation/position/scale") in RAM, writing its address just once. All matrix math, transformation, clipping, culling, shading, and rasterization are performed entirely by the engine. This is not a model where triangles are written to registers one at a time.
- **Main commands**: `MODEL_UPLOAD`; `MAT_TRS` / `MAT_LOOKAT` / `MAT_MUL` / `MAT_SET_VIEW`; `SET_PROJECTION` / `SET_LIGHT` / `SET_FOG`; `DRAW_LIST` / `DRAW_MODEL` / `DRAW_PRIMS` (e.g., for screen-space HUDs); `XFORM_POINTS` (transforms a list of points into screen coordinates and returns them to RAM); `CLEAR` / `PRESENT`.
- **Rendering features**: flat shading of convex polygons (directional + ambient light), per-face fog, a 16-bit Z-buffer, near-plane clipping, back-face culling, normal alpha / additive blending, and wireframe.
- **Render target**: not GVRAM, but the frame buffer. At the end of each frame, drawing proceeds in the order "X68000 screen → Olivia → Sylvia."
- **Limits**: 2048 polygons per frame, 128 models, 1024 vertices / 1024 faces per model, 16 matrix slots.

**Division of labor in Serenity (the approach is decided; the final form is not)**: push as much as possible to the FPGA. In Phase 2, run everything on ARM (option B) to produce reference images. In Phase 3, move rasterization, Z, and compositing to the FPGA (option A: geometry stays on ARM). If circuit headroom remains after Phase 1's compositing results, move geometry to the FPGA as well (option C). Under every option, receiving the 68k's MMIO and exchanging main-RAM data remain on ARM. See Part 2 of the Olivia specification for a comparison of the options.

### 4.4 Video pipeline and layer compositing

px68k renders N3D and the native sprites **directly into the emulator's composited frame buffer (`ScrBuf`)**. The order at the end of each frame is "emulator screen → N3D (Olivia) → native sprites (Sylvia)" ([windraw.c](px68k-libretro/libretro/windraw.c)). Serenity reproduces this order as is.

```mermaid
flowchart LR
    NAT["X68000 native video (CRTC timing, 15/24/31kHz): composites Text / Grp(GVRAM) / BG / standard sprites at real-hardware priority"]
    CAP["Capture: written line by line into DDR3 FB(N)"]
    OLV["Olivia (N3D): draws polygons of the finalized frame into the draw rectangle (CLEAR fills the rectangle)"]
    SYL["Sylvia: draws the finalized queue into FB(N) in ascending Z order (alpha/additive/subtractive/multiplicative)"]
    OUT["Scanout / scaler: outputs the completed FB via VGA at 31kHz"]
    NAT --> CAP --> OLV --> SYL --> OUT
```

- **Layer order**: The standard X68000 layers (text/graphics/BG/sprites) are composited at the native-video stage according to the real hardware's priority registers. **Olivia (N3D)** is drawn on top of that, and **Sylvia** is drawn in front of everything.
- **Olivia's draw rectangle**: Olivia's `CLEAR` fills the inside of the draw rectangle with a solid color, so the X68000 screen underneath that rectangle is hidden (same as N3D).
- **Blending**: Compositing for Olivia and Sylvia is performed against the actual background pixels in the FB, producing the same result as px68k.
- **Triple buffering**: capturing / rendering / displaying rotate across three buffers in DDR3. Display latency is roughly 1–2 frames.
- **Direct output mode**: for Phase 1 or latency-sensitive use, a bypass path remains that sends native video directly to VGA without going through the DDR3 frame buffer (in this mode, Olivia and Sylvia are disabled; 15kHz mode requires a 15kHz-capable monitor).
- Sprite front/back assignment via `LAYER_PRI` is reserved, as it is unimplemented in px68k.

---

## 5. [Important] Points difficult to realize on FPGA, issues, and solutions

> [!WARNING] **Implementation bottlenecks**
> The physical constraints encountered when porting the software implementation (px68k) to the hybrid architecture, and their solutions, are defined below.

### Issue ①: Where to store sprite textures, and memory bandwidth
* **Problem**:
  * px68k sprites are at most 512×512 dots × 16bit. Filling all 256 slots at maximum size would require 128MB (in practice this is much smaller, since allocation is at actual size). Even in typical sprite demos, the total actual data across slots is about 0.5–0.9MB, which **exceeds the entire on-chip M10K capacity (about 496KB)**.
  * Therefore, a scanline approach that performs random per-pixel texture reads on each displayed line cannot sustain 1 pixel/clock as long as textures live in SDRAM/DDR3.
* **Solution (DDR3 frame buffer + band rendering)**:
  * Textures are placed in a reserved region of **HPS DDR3 (theoretical bandwidth 3.2GB/s)**. ARM software manages and copies the texture region for CREATE/DESTROY/UPDATE.
  * At the end of each frame, Sylvia receives the finalized queue, splits the screen into **16-line bands**, and repeats: load a band on-chip → draw the sprites touching that band in ascending Z order → write it back.
  * The rendering budget is one frame (~18ms). At 100MHz and an average of 0.5 pixel/clock, about 900,000 pixels can be drawn (roughly 2.3 screens' worth of a 768×512 display). If rendering does not finish in time, the previous frame is redisplayed (detectable via STATUS).

### Issue ②: Division in the inverse affine transform (Sylvia)
* **Problem**: Per-pixel division would severely hurt FPGA resource usage and Fmax.
* **Solution (DDA)**: The four elements of the inverse matrix, $A = \frac{\cos\theta}{S_x}F_x,\ B = \frac{\sin\theta}{S_y}F_y,\ C = -\frac{\sin\theta}{S_x}F_x,\ D = \frac{\cos\theta}{S_y}F_y$, are computed by ARM **once per sprite**. During scanning, only $(\Delta U, \Delta V) = (A, C)$ needs to be added per step in X.

### Issue ③: Locality of texture reads (Sylvia)
* **Problem**: Rotated sprites read textures diagonally, reducing DDR3 burst efficiency.
* **Solution**: Provide a 16–32KB texture cache (M10K) that loads in 8×8-texel tiles. Sprites that are only scaled (not rotated) can be read with contiguous row reads.

### Issue ④: Contention between CPU writes to GVRAM and display reads
* **Problem**: CPU writes (via H2F) and the CRTC's display reads contend on SDRAM.
* **Solution**: The display-side GVRAM **prefetches the next line while the current one is being displayed**, holding it in an on-chip line buffer (double-buffered) (reading a full 512-word line within only the horizontal blanking period is too time-constrained). The SDRAM arbiter prioritizes display reads over CPU writes (absorbed via a FIFO), smoothing out contention through the FIFO. The existing FPGA-X68k (DE0-CV version) SDRAM path can be reused as is.

### Issue ⑤: CPU–FPGA access latency
* **Problem**: Every time Musashi **reads** an FPGA-side register/VRAM, the ARM core stalls (roughly a few hundred ns to 1µs). This is slower than real-68030 I/O access (120ns to a few hundred ns), slowing down software that makes heavy use of VRAM reads.
* **Solution**: Read GVRAM/TVRAM from the ARM-side shadow (§3). Writes are posted and non-blocking. Status items (VDISP/HSYNC/interrupt cause/Olivia & Sylvia BUSY) are consolidated by the FPGA into a single word, which ARM reads only once per scanline and caches on the ARM side.

### Issue ⑥: Interrupt/timing synchronization
* **Problem**: Much X68000 software synchronizes with the screen via VDISP, raster interrupts (CRTC CIRQ), and MFP timers; at 31kHz the scanline interval is about 32µs. Linux interrupt response latency (tens of µs) cannot keep up.
* **Solution**: Using a dedicated CPU1 plus polling, each time the virtual clock advances by one scanline, the FPGA's scanline counter/event register is read and VDISP/HSYNC/CIRQ are fed into the MFP (ARM side). Drift between virtual time and real time is controlled to stay within 1–2 scanlines.

### Issue ⑦: Cache coherency
* **Problem**: Textures and descriptors written by ARM, and the 68k's main RAM, live in L1/L2 cache and are not visible to FPGA reads via F2SDRAM.
* **Solution**:
  * The FB is mapped Non-cacheable. The GVRAM/TVRAM shadows are ARM-only, so caching can be enabled for them.
  * For Sylvia's textures and descriptors, ARM explicitly cleans the cache before kicking off the FPGA.
  * For Olivia (N3D), the models and draw lists read by ARM, and the polygon lists written by ARM, have their cache cleaned before kicking off the FPGA (proposal).

### Issue ⑧: FPGA resources
* **Measured baseline**: the existing FPGA-X68k (DE0-CV version, including the TG68 CPU and disk emulator) uses **16,837 ALM / 264 M10K blocks** (91% / 86% on a DE0-CV 5CEBA4F23C7).
* **Estimate (DE1-SoC)**:

| Block | ALM | M10K | Notes |
| :--- | :--- | :--- | :--- |
| Standard X68000 video/sound (excluding CPU, MFP, DMAC, FDC, disk emulator, etc.) | 9,000–14,000 | 150–230 | Needs synthesis confirmation |
| HPS bridges / SDRAM arbiter (GVRAM/TVRAM/PCG) / F2SDRAM | 1,000–1,500 | 5–10 | |
| Video capture / frame compositing / scanout / scaler | 2,000–3,000 | 20–40 | |
| Sylvia (band renderer) | 4,000–6,000 | 50–70 | [Details](Sylvia_Sprite_Engine_Spec.en.md) |
| Olivia (N3D rasterizer, option A) | 2,500–3,500 | 11–24 | [Details](Olivia_Polygon_Engine_Spec.en.md) §14.5. Unverified estimate |
| **Total** | **18,500–28,000 (58–87%)** | **236–374 (59–94%)** | **M10K has little headroom at the upper bound** |

* **Mitigations**: reliably removing blocks moved to ARM (CPU, disk emulator, etc.); tuning Sylvia's band height (16→8 lines) or texture-cache capacity to adjust M10K usage; aligning Olivia's Z-buffer to the same band granularity as Sylvia, matching the width of the draw rectangle.

---

## 6. Implementation phases (roadmap)

| Phase | Development content | Completion criteria |
| :--- | :--- | :--- |
| **Phase 0** | **Foundation verification**: GHRD + Linux boot, measuring LW/H2F bridge latency, DDR3 reserved region + F2SDRAM, VGA output from the DDR3 frame buffer, measuring the throughput of continuous writes (VRAM writes) to the H2F bridge | Obtaining measured read/write latency values for the bridges/DDR3. A test pattern on DDR3 is displayed via VGA |
| **Phase 1** | **Combining Musashi 68030 + FPGA video/sound**: CRTC/VC/TVRAM/standard sprites/OPM/ADPCM on FPGA; GVRAM/TVRAM in SDRAM + ARM shadow; MFP/DMAC/FDC/SCSI/RTC/SRAM on ARM | Human68k boots from SCSI (.HDS) and displays via VGA in direct-output mode (including graphics screens), with FM sound playing |
| **Phase 2** | **Capture → DDR3 FB → scaler & reference implementation**: **Olivia runs `px68k-libretro`'s N3D ([native_3d_io.c](px68k-libretro/x68k/native_3d_io.c) / [native_3d.c](px68k-libretro/libretro/native_3d.c)) as is, on ARM (option B)**. Sylvia also runs ahead of time via ARM software rendering (reusing [native_sprite.c](px68k-libretro/libretro/native_sprite.c)) | A 3D shooter demo and a sprite tech demo display correctly under ARM software rendering, yielding reference images |
| **Phase 3** | **Hardware acceleration of Olivia and Sylvia**: Olivia (moving the N3D polygon rasterizer, Z, and compositing to the FPGA, keeping geometry on ARM: option A); Sylvia (band renderer, DDA affine transform, texture cache, 4 blend modes) | Each matches the Phase 2 reference images pixel-for-pixel (excluding rounding differences for Sylvia) |
| **Phase 4** | **Integration and performance confirmation**. If circuit headroom allows, move Olivia's geometry to the FPGA as well (option C) | The sprite tech demo and 3D shooter demo run at the display frame rate (~55.5Hz in 31kHz mode) without dropped frames, and behavior when the rendering budget is exceeded matches the specification |

---

### Appendix: Related source code / documentation links

#### 1. 3D rendering engine "Olivia" (N3D) related
* MMIO / command processing: [px68k-libretro/x68k/native_3d_io.c](px68k-libretro/x68k/native_3d_io.c)
* Geometry / rasterizer: [px68k-libretro/libretro/native_3d.c](px68k-libretro/libretro/native_3d.c) / [px68k-libretro/libretro/native_3d.h](px68k-libretro/libretro/native_3d.h)
* MCP L3 diagnostic tool (`x68k_n3d`): [windows/arcl_l3.c](windows/arcl_l3.c)
* Olivia standalone detailed specification: [Olivia_Polygon_Engine_Spec.en.md](Olivia_Polygon_Engine_Spec.en.md)

#### 2. Sprite engine "Sylvia" related
* MMIO register I/O handler: [px68k-libretro/x68k/native_sprite_io.c](px68k-libretro/x68k/native_sprite_io.c)
* Affine transform / blender rendering core: [px68k-libretro/libretro/native_sprite.c](px68k-libretro/libretro/native_sprite.c)
* Header / data structure definitions: [px68k-libretro/libretro/native_sprite.h](px68k-libretro/libretro/native_sprite.h)
* Sylvia standalone detailed specification: [Sylvia_Sprite_Engine_Spec.en.md](Sylvia_Sprite_Engine_Spec.en.md)

#### 3. Emulator core integration & memory/video integration
* MMIO bus hooks (`0xEB5000` / `0xEB7000`): [px68k-libretro/x68k/bg.c](px68k-libretro/x68k/bg.c)
* GVRAM implementation / memory access routines: [px68k-libretro/x68k/gvram.c](px68k-libretro/x68k/gvram.c)
* Palette table / palette registers: [px68k-libretro/x68k/palette.c](px68k-libretro/x68k/palette.c)
* Frame buffer compositing / end-of-frame flush (order: N3D → native sprites): [px68k-libretro/libretro/windraw.c](px68k-libretro/libretro/windraw.c)
* X68030 built-in SCSI (MB89352) emulation: [px68k-libretro/x68k/spc030.c](px68k-libretro/x68k/spc030.c)
