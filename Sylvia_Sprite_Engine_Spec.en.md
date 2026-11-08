# Hardware Sprite Rendering Engine "Sylvia" Detailed Specification
**Sylvia (Advanced Affine & Blending Sprite Engine) Specification**

[日本語版](Sylvia_Sprite_Engine_Spec.md)

- **Document version**: 1.3.0 (2026-10-25)
- **Target platform**: X68030 Serenity (Cyclone V / DE1-SoC) and `px68k-libretro`
- **Reference implementation**: `px68k-libretro` ([native_sprite_io.c](px68k-libretro/x68k/native_sprite_io.c), [native_sprite.c](px68k-libretro/libretro/native_sprite.c), [native_sprite.h](px68k-libretro/libretro/native_sprite.h), [windraw.c](px68k-libretro/libretro/windraw.c))
- **Codename**: **Sylvia** (the sprite engine paired with the 3D polygon engine, Olivia)
- **Parent specification**: [X68030_Serenity_Spec.en.md](X68030_Serenity_Spec.en.md)

> [!NOTE] **How to read this document**
> This document describes the behavioral specification of `px68k-libretro`'s native sprite extension (`0xEB7000`), as well as the design specification for band rendering, 256 slots, and variable-size texture allocation in X68030 Serenity.

---

## 1. Overview

### 1.1 Position of the Sylvia engine
"Sylvia" is a **scaling, arbitrary-angle rotation, and alpha-blending capable sprite accelerator** designed to go beyond the limits of the real X68000's standard sprites (16×16 dots, 16 colors, up to 128, no scaling/rotation). It provides the same programming model as `px68k-libretro`'s native sprite MMIO (`0xEB7000`).

- **Sylvia (sprite engine)**: up to 256 slots of RGB565 textures, affine transforms (scale/rotate/flip), 4 blend modes, and Z-order sorting. Rendered to the **composited frame buffer (the frontmost layer, on top of all layers including text)**.
- **Olivia (3D polygon engine, N3D-compatible, `0xEB5000`)**: a 3D engine that registers models and draws them via draw lists. Drawn before (behind) Sylvia at the end of each frame.

```
+-------------------------------------------------------------------------------+
|                               X68030 Serenity                                 |
|                                                                               |
|  [Musashi MC68030 @ virtual 25MHz (ARM)]                                      |
|       |                                                                       |
|       +--- (MMIO 0xEB7000) ---> [ARM: Sylvia register interpretation / slot mgmt] |
|       |                              | textures (DDR3) / descriptor list     |
|       |                              v                                        |
|       |                         [FPGA: Sylvia band renderer]                  |
|       |                              | DDA sampling + alpha/add/sub/mul       |
|       +--- (MMIO 0xEB5000) ---> [Olivia] 3D polygons (N3D)                    |
|       |                              |                                        |
|       +--- (0xC00000 GVRAM) --> [X68000 standard video] → capture             |
|                                      |                                        |
|                                      v                                        |
|                     [DDR3 frame buffer (triple buffered)]                     |
|                                      |                                        |
|                                      v                                        |
|                           [Scanout / scaler → VGA]                            |
+-------------------------------------------------------------------------------+
```

### 1.2 Main features
1. **Management of up to 256 sprite slots** (same as px68k):
   - Sprite ID: `0` to `255`. Each slot holds an RGB565 texture of up to 512×512 dots.
   - The draw queue has **256 entries** (the same ID can be drawn at multiple positions).
2. **Affine transforms**:
   - Scaling: fixed-point 8.8 (`0x0001` = 1/256x to `0xFFFF` ≈ 255.996x; `0x0000` is treated as 1.0x).
   - Arbitrary-angle rotation: 16-bit angle (clockwise).
   - Horizontal/vertical flip, arbitrary rotation center.
3. **Color blending**:
   - Transparency determination via a 16-bit color key (`0x0000` is also valid as a key).
   - 8-bit master alpha, 4 compositing operations (normal alpha / additive / subtractive / multiplicative).
4. **Z-order sorting & frame finalization (`CTRL_PRESENT`)**:
   - Drawn in ascending order of Z value (0–65535); larger values are in front. **Ties keep registration order** (px68k's bubble sort is a stable sort).
   - When `CTRL_PRESENT` is used, the finalized queue is redrawn every frame until the next finalization, so a dropped frame on the game side does not cause the screen to go black.

---

## 2. Memory map & MMIO register specification

### 2.1 Address assignment

| Address range | Size | Purpose | Description |
|---|---|---|---|
| `0x00EB7000 - 0x00EB7FFF` | 4KB | **Sylvia MMIO registers** | Registers as seen from the 68k. Held and interpreted by the ARM-side emulator as a byte array |
| `0x00000000 - 0x00BFFFFF` | 12MB | **Main RAM** | Location of the source sprite pixel data (big-endian RGB565) |

### 2.2 MMIO register list (base address: `0xEB7000`)

> [!NOTE] **Reset values**
> In px68k, **all registers are cleared to 0** at initialization and when `CTRL_CLEAR_ALL` is executed. This specification does the same for compatibility. In particular, `ALPHA = 0` means "fully transparent (invisible)" and `SCALE = 0` means "1.0x," so an application must set all parameters for every draw (see the sample code in §5).

| Offset | Register name | Size | R/W | Reset value | Function summary |
|---|---|---|---|---|---|
| `0x000` | `REG_CONTROL` | 8-bit | R/W | `0x00` | Command execution trigger |
| `0x001` | *(reserved)* | 8-bit | - | `0x00` | Unused |
| `0x002` | `REG_SPRITE_ID` | 8-bit | R/W | `0x00` | Target sprite number (**0–255**) |
| `0x003` | *(reserved)* | 8-bit | - | `0x00` | Unused |
| `0x004` | `REG_X_POS` | 16-bit | R/W | `0x0000` | Draw position X (signed 16-bit) |
| `0x006` | `REG_Y_POS` | 16-bit | R/W | `0x0000` | Draw position Y (signed 16-bit) |
| `0x008` | `REG_SCALE_X` | 16-bit | R/W | `0x0000` | X scale factor (8.8 fixed-point; 0 treated as 1.0) |
| `0x00A` | `REG_SCALE_Y` | 16-bit | R/W | `0x0000` | Y scale factor (8.8 fixed-point; 0 treated as 1.0) |
| `0x00C` | `REG_ANGLE` | 16-bit | R/W | `0x0000` | Rotation angle (clockwise) |
| `0x00E` | `REG_CENTER_X` | 16-bit | R/W | `0x0000` | X of the rotation center within the sprite |
| `0x010` | `REG_CENTER_Y` | 16-bit | R/W | `0x0000` | Y of the rotation center within the sprite |
| `0x012` | `REG_FLAGS` | 8-bit | R/W | `0x00` | bit0: flip_x, bit1: flip_y, bit2: enable |
| `0x013` | *(reserved)* | 8-bit | - | `0x00` | Unused |
| `0x014` | `REG_ALPHA` | 8-bit | R/W | `0x00` | Opacity (`0` = transparent to `255` = opaque) |
| `0x015` | *(reserved)* | 8-bit | - | `0x00` | Unused |
| `0x016` | `REG_COLOR_MOD` | 16-bit | R/W | `0x0000` | Reserved (unimplemented in px68k; color does not change depending on the value) |
| `0x018` | `REG_DATA_ADDR` | 24-bit | R/W | `0x000000` | Main-RAM address of the source texture data (3-byte big-endian) |
| `0x01B` | *(reserved)* | 8-bit | - | `0x00` | Unused |
| `0x01C` | `REG_DATA_WIDTH` | 16-bit | R/W | `0x0000` | Texture width (1–512) |
| `0x01E` | `REG_DATA_HEIGHT`| 16-bit | R/W | `0x0000` | Texture height (1–512) |
| `0x020` | `REG_TRANSPARENT`| 16-bit | R/W | `0x0000` | Color-key transparent color (RGB565) |
| `0x022` | *(reserved)* | 16-bit | - | `0x0000` | Unused |
| `0x024` | `REG_Z_ORDER` | 16-bit | R/W | `0x0000` | Display priority (**larger values are drawn in front**) |
| `0x026` | *(reserved)* | 16-bit | - | `0x0000` | Unused |
| `0x028` | `REG_LAYER_PRI` | 8-bit | R/W | `0x00` | Reserved (kept but unused for rendering in px68k) |
| `0x029` | *(reserved)* | 8-bit | - | `0x00` | Unused |
| `0x02A` | `REG_BLEND_MODE` | 8-bit | R/W | `0x00` | Compositing mode (0=normal, 1=additive, 2=subtractive, 3=multiplicative; out-of-range is 0) |
| `0x02B` | *(reserved)* | 8-bit | - | `0x00` | Unused |
| `0x02C` | `REG_STATUS` | 8-bit | R (read-only) | `0x00` | bit0: the last CREATE succeeded and that slot exists (0 after a failed CREATE), bit1: renderer busy (FPGA extension) |

> [!NOTE]
> There is only **one set of registers, not one per slot**. Reading back `REG_DATA_WIDTH`, etc. only returns "the last value written," not the size of a specified slot.

---

### 2.3 Detailed specification of each register

#### (1) `REG_CONTROL` (offset `0x000`, 8-bit, R/W)
Writing triggers processing, after which the corresponding bit is cleared. When multiple bits are set at once, they are processed in the order **CREATE → DESTROY → UPDATE → DRAW → PRESENT → FLUSH → CLEAR_ALL** (the px68k implementation order).

| Bit | Bit name | Function | Description |
|---|---|---|---|
| **bit 0** | `CTRL_CREATE_SPRITE` (0x01) | Create/reshape | Allocates a slot of `DATA_WIDTH`×`DATA_HEIGHT` (each 1–512) and sets `TRANSPARENT`. If an existing slot has a different size, it is recreated (kept as-is if the size is the same). Out-of-range sizes are ignored |
| **bit 1** | `CTRL_DESTROY_SPRITE` (0x02) | Delete | Frees the slot |
| **bit 2** | `CTRL_UPDATE_SPRITE` (0x04) | Pixel transfer | Copies **the data at that moment** from `DATA_ADDR` (an even address whose whole data, `width × height × 2` bytes, fits below `0xC00000`) into the slot (subsequent changes to RAM are not reflected). If `DATA_WIDTH`/`HEIGHT` differ from the slot, it is reshaped (preserving the transparent color) before the transfer |
| **bit 3** | `CTRL_DRAW_SPRITE` (0x08) | Enqueue | Adds the current parameters to the queue (ignored if `FLAGS.enable=0`, the slot does not exist, or the queue is full (256)) |
| **bit 4** | `CTRL_CLEAR_ALL` (0x10) | Clear all | Discards all slots, clears both the queue and the finalized queue, **resets all registers to 0**, and exits PRESENT mode |
| **bit 5** | `CTRL_FLUSH_QUEUE` (0x20) | Draw queue | Draws the queue. **Normally does not need to be issued by the application** (executed automatically at the end of the frame; see §2.4) |
| **bit 6** | `CTRL_PRESENT` (0x40) | Finalize frame | Z-sorts the current queue and moves it to the finalized queue, emptying the queue. From then on the system is in "PRESENT mode" |
| bit 7 | Reserved | Reserved | Write 0 |

#### (2) `REG_X_POS` / `REG_Y_POS` (offsets `0x004`, `0x006`, signed 16-bit big-endian)
**Signed 16-bit integers (-32768 to +32767)**. Portions extending off-screen are clipped.

> [!CAUTION] **Definition of the coordinate origin (anchor point)**
> `X_POS`/`Y_POS` is **not** "the center of the sprite." The position `(CENTER_X, CENTER_Y)` on the bitmap lands at screen position **`(X_POS + CENTER_X, Y_POS + CENTER_Y)`**. This definition holds regardless of rotation, scaling, or flipping. To center the sprite at screen position `(target_x, target_y)`:
> ```c
> REG_X_POS = target_x - CENTER_X;
> REG_Y_POS = target_y - CENTER_Y;
> ```

#### (3) `REG_SCALE_X` / `REG_SCALE_Y` (offsets `0x008`, `0x00A`)
Fixed-point 8.8 format. `0x0100` = 1.0, `0x0200` = 2.0, `0x0080` = 0.5. `0x0000` is treated as 1.0.

#### (4) `REG_ANGLE` (offset `0x00C`)
- Positive is clockwise (screen coordinates have Y pointing down). `0x4000` ≈ 90°, `0x8000` ≈ 180°, `0xC000` ≈ 270°.
- px68k converts via `angle × 2π / 65535`, so `0xFFFF` = 360° (= 0°). The hardware uses `angle × 2π / 65536` (a sin/cos LUT with, e.g., 1024 entries, plus interpolation). The difference is at most about 0.0055°, which is not visually perceptible.

#### (5) `REG_CENTER_X` / `REG_CENTER_Y` (offsets `0x00E`, `0x010`)
The pivot for rotation/scaling (sprite-local coordinates, unsigned 16-bit). Normally `(width / 2, height / 2)`.

#### (6) `REG_FLAGS` (offset `0x012`)
- **bit 0 (`flip_x`)** / **bit 1 (`flip_y`)**: flipping. Flips about the center in the sprite's own coordinate system, before scaling and rotation (see $F_x, F_y$ in §3.2). A flipped sprite rotates in the same direction as an unflipped one.
- **bit 2 (`enable`)**: if `0`, `CTRL_DRAW_SPRITE` is ignored.

#### (7) `REG_ALPHA` (offset `0x014`)
- `0`: fully transparent (result is the unchanged background) / `1`–`254`: semi-transparent / `255`: fully opaque.

#### (8) `REG_DATA_ADDR` (offset `0x018`, 24-bit big-endian)
A real main-RAM address (`0x000000` to `0xBFFFFF`). An UPDATE with an odd address, or whose data end (`DATA_ADDR + width × height × 2`) goes past `0xC00000`, does not transfer pixels (the slot content is unchanged). Data is big-endian RGB565, with row pitch = width × 2 bytes.

#### (9) `REG_TRANSPARENT` (offset `0x020`)
Color key (RGB565). **Recorded into the slot at CREATE time** (preserved on a reshape via UPDATE). Matching texels are not drawn.

#### (10) `REG_Z_ORDER` (offset `0x024`)
Larger values are in front. The queue is sorted in ascending order (small→large) and drawn in that order. Ties keep registration order.

> [!NOTE]
> `native_sprite_io.c` stable-sorts the queue in ascending order and overwrites sequentially, so "larger values are in front" (the struct comment in `native_sprite.h` has been corrected to match).

#### (11) `REG_BLEND_MODE` (offset `0x02A`)
Composites the background pixel ($Dst$, the value in the composited frame buffer) and the sprite pixel ($Src$) per R/G/B channel (R,B: 5 bits, G: 6 bits). $Max$ is 31 for R,B and 63 for G. Division truncates toward zero.

| Value | Mode name | Formula | Use |
|---|---|---|---|
| `0` | **Normal** | $Out = \lfloor \frac{Src \cdot \alpha + Dst \cdot (255 - \alpha)}{255} \rfloor$ ($Src$ when $\alpha = 255$) | Standard alpha blending |
| `1` | **Additive** | $Tmp = \min(Src + Dst, Max)$, $Out = \lfloor \frac{Tmp \cdot \alpha + Dst \cdot (255 - \alpha)}{255} \rfloor$ | Glow effects such as explosions or beams |
| `2` | **Subtractive**| $Tmp = \max(Dst - Src, 0)$, same as above | Shadows/darkening |
| `3` | **Multiply** | $Tmp = \lfloor \frac{Src \cdot Dst}{Max} \rfloor$, same as above | Color filters |

- Pixels with $\alpha = 0$ remain the unchanged background (equivalent to skipping the draw).
- "Dividing by 255" should not use an approximation such as $(x \cdot 257 + 257) \gg 16$ on the FPGA; **to match px68k exactly, implement it with a constant divider (multiply + correction)**.

### 2.4 Automatic end-of-frame flush and `CTRL_PRESENT`

In px68k, `CTRL_FLUSH_QUEUE` is automatically executed at the end of the emulator's frame rendering (`WinDraw_Draw()`). Early sprite demos also relied on this automatic flush without explicitly issuing `CTRL_FLUSH_QUEUE`/`CTRL_PRESENT`.

| Mode | Behavior at end of frame (VBlank) |
|---|---|
| **PRESENT not used** (default) | The current queue is Z-sorted, drawn, and then emptied |
| **PRESENT used** (after `CTRL_PRESENT` has been written at least once) | The finalized queue is drawn (not cleared; the same content is drawn every frame until the next PRESENT) |

> [!WARNING] **Intentional differences from px68k**
> - If the application explicitly issues **`CTRL_FLUSH_QUEUE` mid-frame**, px68k draws into `ScrBuf` at that moment (which may later be partially overwritten by emulator rendering of subsequent lines). On this hardware, that queue's content is **deferred to the end-of-frame draw of that same frame** (so it is always displayed on top).
> - In PRESENT mode, issuing an explicit FLUSH causes px68k to draw the finalized queue twice (making translucency appear darker), but this hardware ignores it.

- **Frames that are not displayed (frame skip)**: px68k does not run the end-of-frame draw at all. In non-PRESENT mode the queue is emptied, as FLUSH would do (it is just not drawn). In PRESENT mode nothing happens. If the queue were kept, the next displayed frame would also draw sprites at stale positions, and the 256-entry limit would drop new draws.
- **No leftovers from the previous frame**: px68k draws sprites directly into the composited frame buffer (`ScrBuf`). The emulator does not redraw unchanged lines, so the lines a sprite was drawn on are marked for redraw (`TextDirtyLine`) in the next frame. This prevents trails and the repeated blending of translucent/additive sprites (getting stronger every frame). This hardware draws onto a fresh captured image every frame, so it does not need this.
- **Save states**: registers, the queue, the finalized queue, PRESENT mode and slot pixels are saved. Pixels are saved as far as they fit in a fixed 2MB area; slots that do not fit keep only their size and transparent color, and are recreated on load as empty slots filled with the transparent color.

---

## 3. Affine transform algorithm & rendering path

### 3.1 Rendering path (px68k-compliant)

```mermaid
flowchart TD
    Start["Draw request"] --> C1{"Rotation 0, no flip, alpha 255, BLEND 0?"}
    C1 -- Yes --> C2{"1:1 scale (Scale == 1.0)?"}
    C2 -- Yes --> Fast["Fast path: 1:1 rect copy + color key"]
    C2 -- No --> Scaled["Scaled path: independent X/Y DDA scaling + color key"]
    C1 -- No --> Full["Full affine path: inverse-matrix DDA sampling + blender"]
```

- The top-left position for the Fast/Scaled paths is `fast_x = X_POS + CENTER_X - (int)(CENTER_X × ScaleX)` (same for Y). At 1:1 scale this is simply `X_POS`.
- The texture increment for the Scaled path is `(width << 16) / dst_width` (`dst_width = (int)(width × ScaleX)`).
- `COLOR_MOD` is unimplemented (the color does not change), so it is not used for path selection. Previously any value other than `0xFFFF` (including the reset value of 0) sent the sprite to the Full path even though it looked the same. The hardware uses the same path-selection conditions as px68k (since the sampling-position rounding differs slightly between the Fast/Scaled and Full paths).
- A sprite with `ALPHA = 0` is not drawn (fully transparent; the background stays).

### 3.2 Inverse affine transform and DDA

The forward transform matrix $M$ (where $F_x, F_y = \pm 1$ represent flipping):

$$M = R(\theta) \cdot S \cdot F = \begin{pmatrix} \cos\theta \cdot S_x F_x & -\sin\theta \cdot S_y F_y \\ \sin\theta \cdot S_x F_x & \cos\theta \cdot S_y F_y \end{pmatrix}$$

Flip ($F$) and scale ($S$) are applied first in the sprite's own coordinate system, then rotation ($R$). Even when the X and Y scales differ, the sprite is not sheared when rotated.

Since $\det M = S_x S_y F_x F_y$, the inverse matrix $M^{-1} = F^{-1} S^{-1} R(-\theta)$ is:

$$M^{-1} = \begin{pmatrix} A & B \\ C & D \end{pmatrix} = \begin{pmatrix} \frac{\cos\theta}{S_x} F_x & \frac{\sin\theta}{S_x} F_x \\ -\frac{\sin\theta}{S_y} F_y & \frac{\cos\theta}{S_y} F_y \end{pmatrix}$$

Texture coordinates:

$$U = A \cdot (X_{scr} - X_{pos} - C_x) + B \cdot (Y_{scr} - Y_{pos} - C_y) + C_x$$
$$V = C \cdot (X_{scr} - X_{pos} - C_x) + D \cdot (Y_{scr} - Y_{pos} - C_y) + C_y$$

- **Draw region**: the bounding box obtained by transforming the texture's four corners with $M$ (rounded outward: `floor` on the min side, `ceil` on the max side, inclusive of the max), clipped to the screen. Within this region, pixels whose $(U, V)$ falls outside the texture are not drawn.
- **Rounding rule**: $(U, V)$ are converted to integers with **`floor`** ($-1 < U < 0$ is outside the texture). The previous implementation truncated toward zero (C's `(int)`), which made only the left and top edges of the texture look one texel thicker. Samples are taken at the pixel's top-left (integer coordinates), matching the Fast path.
- Drawing is skipped only when $\det M = 0$ (or non-finite); with scales of at least 1/256 this does not normally happen.
- **DDA**: for each step of 1 in X, $U \mathrel{+}= A,\ V \mathrel{+}= C$. The starting value of each line, $U_0 + B \cdot row$, is computed with a single multiplication, limiting DDA error accumulation to within one line (at most 768 steps). Fixed-point uses signed 16.16 format (error over 768 steps is about 0.006 texels).

> [!TIP] **Matrix computation happens on the ARM side**
> Since $A, B, C, D$, the initial values, and the bounding box are each needed only once per sprite, ARM computes them using the same float arithmetic as px68k (`cosf`/`sinf`) and stores them as fixed-point values in the descriptor. This removes the need for a sin/cos LUT or a divider on the FPGA, and improves fidelity to px68k.

---

## 4. FPGA hardware circuit architecture

### 4.1 Division of labor between ARM and FPGA

| Processing | Owner | Content |
|---|---|---|
| Holding MMIO registers (`0xEB7000`) / command interpretation | ARM | Logic equivalent to px68k's [native_sprite_io.c](px68k-libretro/x68k/native_sprite_io.c) |
| Slot management (CREATE/DESTROY/reshape) | ARM | Allocates from the DDR3 texture pool, **per slot, at the actual size (width × height × 2 bytes)** (§4.1.1) |
| Pixel transfer (UPDATE) | ARM | Copies from main RAM (DDR3) to the texture region (+ cache flush) |
| Queue / finalized queue / stable Z-sort | ARM | Up to 256 entries |
| Matrix and bounding-box computation, descriptor-list generation | ARM | Written out to DDR3 at the start of VBlank, then kicks off the FPGA |
| Band rendering (DDA sampling / color key / blending) | **FPGA** | Defined in this chapter |

### 4.1.1 Texture pool allocation (variable size)

When px68k creates a slot, it allocates only the actual size via `malloc(width × height × 2)`, and does not create the slot if allocation fails ([native_sprite.c](px68k-libretro/libretro/native_sprite.c)). Sylvia likewise allocates at variable size.

| Item | Specification |
| :--- | :--- |
| Pool | A reserved DDR3 region (`reserved-memory`). Size determined by configuration (default 32MB). Setting it to 128MB, enough to fill all 256 slots at the maximum size of 512×512, eliminates allocation failures entirely |
| Allocation granularity | width × height × 2 bytes, rounded up to 64-byte units (matching DDR3 burst reads). Row pitch is width × 2 bytes, same as px68k |
| Allocation method | ARM software allocates from a free-list (e.g., best-fit). CREATE performs a new allocation; a reshape that changes size (CREATE/UPDATE) frees and reallocates (same as px68k's Destroy → Create) |
| Timing of freeing | Regions freed by DESTROY or a reshape are **not reused while the FPGA might still be reading them**. They are returned to the free pool only after the frame currently being rendered (`STATUS.BUSY` = 1) finishes |
| Handling fragmentation | If the total free space is sufficient but no contiguous region is available, in-use textures are compacted (moved) while the FPGA is not rendering, and then the allocation is retried. Since ARM rebuilds the descriptors from the slot table every frame, moving textures requires no change on the FPGA side |
| On allocation failure | If compaction still cannot free enough space, the slot is not created, just as with a `malloc` failure in px68k. `REG_STATUS` bit0 (the last CREATE succeeded and that slot exists) becomes 0 ([native_sprite_io.c](px68k-libretro/x68k/native_sprite_io.c)) |
| What the FPGA sees | Only the descriptor's `tex_base` (the DDR3 address of the texture start) and `tex_w`/`tex_h`. The allocation scheme has no effect on the FPGA circuit |

The pool's default value of 32MB is provisional. Actual usage from the sprite tech demo and others under ARM software rendering in Phase 2 will be recorded and used to finalize this value.

### 4.2 Descriptor format (64 bytes/entry, proposal)

| Field | Bit width | Content |
|---|---|---|
| `tex_base` | 32 | Texture start (DDR3 physical address) |
| `tex_w`, `tex_h` | 16 × 2 | Texture dimensions (row pitch is `tex_w` × 2 bytes) |
| `transparent` | 16 | Color key |
| `alpha`, `blend`, `path` | 8 + 2 + 2 | Alpha, blend mode, rendering path (Fast/Scaled/Full) |
| `bbox_x0, bbox_y0, bbox_x1, bbox_y1` | 16 × 4 | Clipped draw rectangle |
| `u0, v0` | 32 × 2 | $(U, V)$ at the top-left of the rectangle (16.16) |
| `A, B, C, D` | 32 × 4 | Inverse matrix (16.16) |

### 4.3 Block diagram

```
+---------------------------------------------------------------------------------------+
| Cyclone V FPGA (Sylvia Band Renderer)                                                 |
|                                                                                       |
|   [CSR (LW H2F)] DESC_BASE / DESC_COUNT / FB_BASE / FB_PITCH / START / STATUS         |
|          |                                                                            |
|          v                                                                            |
|   +-------------------+      +---------------------+      +-----------------------+   |
|   | Descriptor Fetch  | ---> | Band Binner         | ---> | Affine DDA Core       |   |
|   | (F2SDRAM read)    |      | (bbox/band intersect)|      | (U,V gen / bounds chk)|   |
|   +-------------------+      +---------------------+      +-----------------------+   |
|                                                                       |               |
|                                                                       v               |
|   +-------------------+      +---------------------+      +-----------------------+   |
|   | Texture Fetch     | ---> | Texture Cache       | ---> | ColorKey & Blender    |   |
|   | (F2SDRAM, 8x8 tile)|     | (16-32KB M10K)      |      | (alpha/add/sub/mul)   |   |
|   +-------------------+      +---------------------+      +-----------------------+   |
|                                                                       |               |
|                                                                       v               |
|   +------------------------------------------------+                                  |
|   | Band Buffer (ping-pong 2 x 768 x 16 line x 16bit) | <== FB read / write-back      |
|   +------------------------------------------------+         (F2SDRAM, sequential)    |
+---------------------------------------------------------------------------------------+
```

### 4.4 Operating sequence
1. At the start of VBlank, ARM writes the descriptor list (ascending Z order) to DDR3 and kicks `START`. `STATUS.BUSY` = 1. Sylvia begins rendering from the band on which Olivia (N3D) has already finished drawing into that frame's captured image (see the parent spec §4.4; a proposal for sharing band processing with Olivia is in the Olivia spec §14.2).
2. The screen is divided from the top into 16-line bands. Band $k$ is read from the FB into the band buffer (while the previous band is written back simultaneously: ping-pong).
3. Descriptors are scanned in order; for each whose bbox intersects the band, the bbox's X range is scanned via DDA for each intersecting line, fetching texels → color key → blend → update the band buffer.
4. Once all bands are complete, `STATUS.BUSY` = 0 and a `DONE` interrupt/flag is raised. This FB is passed to the display queue.
5. If processing does not finish by the next VBlank, `OVERRUN` is set and display continues showing the previous frame's completed FB.

### 4.5 Performance estimate
- At a 100MHz clock, 1 pixel/clock on a cache hit. Estimating an average of 0.5 pixel/clock including cache misses and band I/O, about 900,000 pixels can be processed per frame (~18ms).
- This can cover roughly 2.3 screens' worth of bbox area for a 768×512 display (393,000 pixels). A scene with one full-screen-clearing sprite plus a few dozen small/medium sprites is expected to fit within this budget (to be confirmed by measuring bbox area under ARM software rendering in Phase 2).
- DDR3 bandwidth for band I/O: 768×512×2 bytes × 2 (read + write) × 55.5Hz ≈ 87MB/s. Even adding texture reads, this is comfortably small relative to DDR3 (theoretical 3.2GB/s).

### 4.6 Resource estimate (Cyclone V 5CSEMA5F31C6)

| Unit | ALMs | M10K | DSP | Notes |
|---|---|---|---|---|
| CSR / descriptor fetch / band binner | ~800 | 4 | 0 | Descriptor FIFO |
| Affine DDA core | ~1,000 | 0 | 2-4 | Per-line-start multiply + adders |
| Texture fetch & cache | ~1,200 | 14-28 | 0 | 16-32KB |
| Color key & blender | ~900 | 0 | 6 | R/G/B multiply + constant division by 255 |
| Band buffer (ping-pong) | ~300 | 40 | 0 | 768×16×16bit×2 (20 if using 8-line bands) |
| F2SDRAM interface / arbiter | ~800 | 4 | 0 | |
| **Total** | **~5,000** | **62-76** | **8-10** | ALM ~16%, M10K ~16-19% |

---

## 5. Programming guide (C sample code)

Example control code compatible with `px68k-libretro`'s native sprite engine (`0xEB7000`).

```c
#include <stdint.h>

#define SYLVIA_BASE          0xEB7000
#define SYLVIA_REG_U8(off)   (*(volatile uint8_t  *)(SYLVIA_BASE + (off)))
#define SYLVIA_REG_U16(off)  (*(volatile uint16_t *)(SYLVIA_BASE + (off)))

/* Command bits */
#define CTRL_CREATE_SPRITE   0x01
#define CTRL_DESTROY_SPRITE  0x02
#define CTRL_UPDATE_SPRITE   0x04
#define CTRL_DRAW_SPRITE     0x08
#define CTRL_CLEAR_ALL       0x10
#define CTRL_FLUSH_QUEUE     0x20
#define CTRL_PRESENT         0x40

/* 1. Register a sprite and transfer its pixels */
void sylvia_init_sprite(int id, int w, int h, uint16_t transparent, const void *pixel_data)
{
    uint32_t addr = (uint32_t)pixel_data;          /* must be below 0xC00000 */

    SYLVIA_REG_U8(0x002)  = (uint8_t)id;
    SYLVIA_REG_U16(0x01C) = (uint16_t)w;            /* 1-512 */
    SYLVIA_REG_U16(0x01E) = (uint16_t)h;            /* 1-512 */
    SYLVIA_REG_U16(0x020) = transparent;            /* recorded at CREATE time */
    SYLVIA_REG_U8(0x000)  = CTRL_CREATE_SPRITE;

    SYLVIA_REG_U8(0x018)  = (uint8_t)(addr >> 16);
    SYLVIA_REG_U8(0x019)  = (uint8_t)(addr >> 8);
    SYLVIA_REG_U8(0x01A)  = (uint8_t)(addr & 0xFF);
    SYLVIA_REG_U8(0x000)  = CTRL_UPDATE_SPRITE;     /* the data at this moment is copied */
}

/* 2. Enqueue a sprite draw specified by its screen-space center
 *    w, h are that slot's texture dimensions (since there is only one set of
 *    registers, pass the values your own code tracked; do not read back REG_DATA_WIDTH) */
void sylvia_draw_sprite(int id, int w, int h, int center_x_scr, int center_y_scr,
                        int scale_8_8, uint16_t angle, int z_order,
                        int alpha, int blend_mode, int flip_x)
{
    int half_w = w / 2;
    int half_h = h / 2;

    SYLVIA_REG_U8(0x002)  = (uint8_t)id;

    /* position = center - pivot, to place the sprite at the screen center */
    SYLVIA_REG_U16(0x004) = (uint16_t)(center_x_scr - half_w);
    SYLVIA_REG_U16(0x006) = (uint16_t)(center_y_scr - half_h);

    SYLVIA_REG_U16(0x008) = (uint16_t)scale_8_8;
    SYLVIA_REG_U16(0x00A) = (uint16_t)scale_8_8;
    SYLVIA_REG_U16(0x00C) = angle;
    SYLVIA_REG_U16(0x00E) = (uint16_t)half_w;
    SYLVIA_REG_U16(0x010) = (uint16_t)half_h;
    SYLVIA_REG_U8(0x014)  = (uint8_t)alpha;         /* reset value 0 = invisible, so always set it */
    SYLVIA_REG_U16(0x016) = 0xFFFF;                 /* COLOR_MOD: reserved (unimplemented); 0xFFFF recommended */
    SYLVIA_REG_U16(0x024) = (uint16_t)z_order;
    SYLVIA_REG_U8(0x028)  = 0;                      /* LAYER_PRI: reserved */
    SYLVIA_REG_U8(0x02A)  = (uint8_t)blend_mode;

    /* flags: draw enable + flip */
    SYLVIA_REG_U8(0x012)  = 0x04 | (flip_x ? 0x01 : 0x00);

    /* add to the queue */
    SYLVIA_REG_U8(0x000)  = CTRL_DRAW_SPRITE;
}

/* 3. Finalize at the end of the frame (optional; call every frame if used.
 *    If not called, the queue at that point is automatically drawn and cleared
 *    at the end of the frame (VBlank)) */
void sylvia_end_frame(void)
{
    SYLVIA_REG_U8(0x000)  = CTRL_PRESENT;
}
```

---

## 6. Summary

1. **px68k-compatible programming model**:
   - Register meaning, reset values, command processing order, anchor coordinates, stable Z-sort, and blend formulas are defined to match the px68k implementation. The only intentional differences are the two points in §2.4.
2. **A feasible hardware architecture**:
   - Placing textures and the frame buffer in DDR3, and sequentializing background access via band rendering, avoids the bandwidth and on-chip memory constraints of the FPGA-side SDRAM.
   - Leaving matrix computation to ARM and having the FPGA focus solely on DDA + blending keeps the circuit size to about 5,000 ALM.
3. **Integration with Olivia**:
   - Sylvia draws on top of (in front of) the screen that was drawn in the order "captured image → Olivia (N3D)" at the end of the frame.

---

## 7. Appendix: Related source code / documentation links

### 7.1 Sylvia (sprite) related source
* MMIO register I/O handler: [px68k-libretro/x68k/native_sprite_io.c](px68k-libretro/x68k/native_sprite_io.c)
* Affine transform / blender rendering core: [px68k-libretro/libretro/native_sprite.c](px68k-libretro/libretro/native_sprite.c)
* Header / data structure definitions: [px68k-libretro/libretro/native_sprite.h](px68k-libretro/libretro/native_sprite.h)
* Automatic end-of-frame flush: [px68k-libretro/libretro/windraw.c](px68k-libretro/libretro/windraw.c)
* MMIO address hooks: [px68k-libretro/x68k/bg.c](px68k-libretro/x68k/bg.c)

### 7.2 System integration specifications
* X68030 Serenity overall specification: [X68030_Serenity_Spec.en.md](X68030_Serenity_Spec.en.md)
* 3D polygon engine (N3D-compatible) detailed specification: [Olivia_Polygon_Engine_Spec.en.md](Olivia_Polygon_Engine_Spec.en.md)
