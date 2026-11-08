# Native 3D Rendering Engine "Olivia" Detailed Specification
**Olivia (Native 3D Engine, N3D-compatible) Specification**

[日本語版](Olivia_Polygon_Engine_Spec.md)

- **Document version**: 3.1.0 (2026-10-25)
- **Target platform**: X68030 Serenity (Cyclone V / DE1-SoC) and `px68k-libretro`
- **Codename**: **Olivia** (the 3D polygon engine paired with the sprite engine, Sylvia)
- **Parent specification**: [X68030_Serenity_Spec.en.md](X68030_Serenity_Spec.en.md)

> [!NOTE] **How to read this document**
> This document transcribes the implementation of `px68k-libretro`'s **N3D (native 3D extension, `0xEB5000`)** as a specification.
> - **Part 1 (§1–§11)**: N3D's actual behavior. Every statement is backed by a source-code reference.
> - **Part 2 (§12 onward)**: **Proposals** for how Serenity divides work between ARM and FPGA. These have no code backing and are unverified.

---

## 0. Reference implementation and citation format

### 0.1 Reference implementation files

| Abbr. | File | Content |
| :--- | :--- | :--- |
| **io** | [px68k-libretro/x68k/native_3d_io.c](px68k-libretro/x68k/native_3d_io.c) | MMIO decoding, command processing, frame finalization, save states |
| **r** | [px68k-libretro/libretro/native_3d.c](px68k-libretro/libretro/native_3d.c) | Matrix math, transforms, projection, lighting, rasterizer |
| **h** | [px68k-libretro/libretro/native_3d.h](px68k-libretro/libretro/native_3d.h) | Rasterizer-side types and limits |
| **g** | `n3d.h` | Header for the 68k program (guest) side |
| **app** | `demo3d.c` | 3D shooter demo (a real usage example) |
| **bg** | [px68k-libretro/x68k/bg.c](px68k-libretro/x68k/bg.c) | MMIO address dispatch |
| **w** | [px68k-libretro/libretro/windraw.c](px68k-libretro/libretro/windraw.c) | End-of-frame draw order |
| **lr** | [px68k-libretro/libretro.c](px68k-libretro/libretro.c) | Time advancement, save-state registration |
| **plan** | `PORT_PLAN.md` | Early design notes (some parts disagree with the implemented code; see §11) |

### 0.2 Citation notation
`[io:319-331]` means "lines 319–331 of `native_3d_io.c`." **Where the code and the early design notes (`plan`) disagree, the code is authoritative**.

---

# Part 1: N3D's Actual Behavior

## 1. Position and design philosophy

- The 68k program performs neither matrix math nor polygon processing. It places models, matrices, and draw lists in RAM and simply passes their addresses to the MMIO. All transformation and rasterization are done by the emulator (host) side, drawing directly into the same screen buffer `ScrBuf` (RGB565) used by the native sprites. [h:8-14]
- Every single byte written to the MMIO triggers the emulator's memory callback. For this reason, an API that streams vertices or matrices into registers one word at a time is **deliberately not provided**. Large data is built as an array in RAM, and its address is written to `REG_ARG_ADDR` just once. [io:8-11] [g:6-10]
- The implementation was built in stages: P1 (screen-space convex polygons) → P2 (matrices and models) → P3 (Z-buffer, near clipping, lighting, fog); the current stage is P3. [h:17-21] [g:12-16]

## 2. Address and integration

| Item | Content | Reference |
| :--- | :--- | :--- |
| Address | `0xEB5000 - 0xEB5FFF` (4KB). `0xEB6000` is native Grp, `0xEB7000` is the native sprite engine | [io:4-6, 37-38] [g:22] |
| Read/write dispatch | At the top of `BG_Read`/`BG_Write`, the range `0xEB5000 ≦ adr < 0xEB6000` is routed to `Native3DIO_Read`/`Write` | [bg:134-137] [bg:169-172] |
| Initialization | `Native3DIO_Init()` is called from BG initialization | [bg:125-128] [io:280-298] |
| Render target | The same `ScrBuf` used by the native sprites. Pitch is fixed at `FULLSCREEN_WIDTH × 2` | [w:118-120] [w:398-399] [h:53-55] |
| End-of-frame drawing | `Native3DIO_FlushQueue()` is called **before** the native sprite flush (3D is drawn behind, sprites in front) | [w:405-410] [io:905-909] |
| Time advancement | `Native3DIO_Tick(FRAMERATE)` advances the emulated time by one frame, every frame | [lr:2481-2482] [io:184-188] |
| Save state | Registers, both queues, time, and the geometry (matrix registers, view-matrix slot, projection, light, fog, Z-enable, draw rectangle, and all models) are saved. The Z-buffer is not saved because it is cleared before every frame is drawn | [lr:1660-1661] [io:917-934] |
| Enablement | Only active when built with `USE_NATIVE_3D_IO` | [bg:33] [w:45] |

### 2.1 Layer order
At the end of each frame, drawing proceeds in the order "the emulator's composited X68000 screen (`ScrBuf`) → N3D → native sprites." N3D is drawn in front of all X68000 layers (including text), and behind the native sprites. [w:405-410]

Note that `CMD_CLEAR` fills the inside of the draw rectangle with a solid color, so **the X68000 screen within that rectangle is hidden by N3D**. [r:119-139] The 3D shooter demo sets the draw rectangle to `(0, VP_Y, SCR_W, VP_H)`. [app:811]

## 3. Register map (base `0xEB5000`)

Registers are held in a 4KB byte array `g_regs`, in the same big-endian order as the 68k. [io:147, 241-265]

| Offset | Name | Type | Content | Reference |
| :--- | :--- | :--- | :--- | :--- |
| `0x000` | `REG_CMD` | u8 | Writing executes the command; returns to `0x00` (NOP) after execution | [io:41, 815-886] |
| `0x002` | `REG_STATUS` | u16 RO | `0x0001` OK / `0x0002` OVERFLOW / `0x0004` BADARG. **Overwritten** (not OR'd) on each command | [io:42, 106-108] |
| `0x004` | `REG_ARG_ADDR` | u32 | Address of the argument array (guest RAM) | [io:43] |
| `0x008` | `REG_ARG_COUNT` | u16 | Element count | [io:44] |
| `0x00A` | `REG_MODEL_ID` | u8 | Model number | [io:45] |
| `0x00C` | `REG_MAT_DST` | u8 | Matrix slot (write target / destination) | [io:46] |
| `0x00D` | `REG_MAT_SRC` | u8 | Matrix slot (right-hand side of MAT_MUL) | [io:47] |
| `0x00E-0x012` | `REG_ANGLE_X/Y/Z` | u16 | Rotation angle. `0x10000` is a full turn | [io:48-50] [g:195-196] |
| `0x014-0x01C` | `REG_TX/TY/TZ` | i32 | Translation (Q16.16) | [io:51-53] |
| `0x020` | `REG_SCALE` | u16 | Scale (Q8.8; 0 means 1.0) | [io:54] [r:450] |
| `0x022` | `REG_VP_CX` | u16 | Projection center X | [io:55] |
| `0x024` | `REG_VP_CY` | u16 | Projection center Y | [io:56] |
| `0x026` | `REG_VP_DIST` | u16 | Focal distance (Q8.8, pixels) | [io:57] |
| `0x028` | `REG_VP_W` | u16 | Draw rectangle width | [io:58] |
| `0x02A` | `REG_VP_H` | u16 | Draw rectangle height | [io:59] |
| `0x02C` | `REG_NEAR` | u32 | Near plane (Q16.16) | [io:60] |
| `0x030` | `REG_FAR` | u32 | Distance at which fog reaches maximum | [io:61, 647-652] |
| `0x034-0x038` | `REG_LIGHT_X/Y/Z` | i16 | Direction of the directional light (camera space, Q1.14) | [io:62-64] |
| `0x03A` | `REG_LIGHT_AMB` | u8 | Ambient light (0–255) | [io:65] |
| `0x03C` | `REG_FOG_COLOR` | u16 | Fog color (RGB565) | [io:66] |
| `0x03E` | `REG_CLEAR_COLOR` | u16 | Clear color (RGB565) | [io:67] |
| `0x040` | `REG_FLAGS` | u16 | bit1: Z-buffer enabled / bit3: render everything as wireframe | [io:68, 543-544, 697] [g:103-104] |
| `0x042` | `REG_GLOBAL_ALPHA` | u8 | Default alpha. 0 is treated as 255 | [io:69, 539] |
| `0x043` | `REG_BLEND_MODE` | u8 | 1 = additive, anything else = normal | [io:70, 541-542] |
| `0x044` | `REG_POLY_COUNT` | u32 RO | Number of faces actually drawn in the last render | [io:71, 745] |
| `0x048` | `REG_PIXEL_COUNT` | u32 RO | Number of pixels actually written in the last render | [io:72, 746] |
| `0x04C` | `REG_VP_X` | u16 | Top-left X of the draw rectangle | [io:73] |
| `0x04E` | `REG_VP_Y` | u16 | Top-left Y of the draw rectangle | [io:74] |
| `0x050` | `REG_COLOR_MOD` | u16 | `0xFFFF` = use the model's face color / otherwise = **replace with this color** | [io:75] [r:930] |
| `0x054` | `REG_FOG_NEAR` | u32 | Distance at which fog starts (Q16.16) | [io:76] |
| `0x058` | `REG_ARG_ADDR2` | u32 | Output address (XFORM_POINTS) | [io:77] |
| `0x05C` | `REG_TIME_US` | u32 RO | Emulated time (µs) captured by `CMD_CLOCK` | [io:79, 819-821] |
| `0x060` | `REG_DEBUG` | u16 | bit0: force wireframe / bit1: show bounding box | [io:80, 556-563] [h:183-184] |

- **Reads**: every offset returns the last value written (or the value of the RO register). Out-of-range offsets return `0xFF`. [io:790-798]
- **Write-protected**: writes to `REG_STATUS`, `REG_POLY_COUNT` through `REG_PIXEL_COUNT`, and `REG_TIME_US` are ignored. [io:807-811]
- **Initial values**: all registers are 0, except `VP_W = VP_H = 256`, `COLOR_MOD = 0xFFFF`, and `FLAGS = 0x0002` (Z enabled). [io:282, 291-295]
- **Initial internal state**: all matrices are identity, the view matrix is slot 0, projection center (128, 128), focal distance 1.0 pixel, near plane 1.0, light (0, -11585, -11585) with ambient 80, no fog, Z enabled. [r:1042-1061] Registers such as `REG_VP_CX` remain at 0, so register values and internal state do not match until `CMD_SET_PROJECTION` is issued.

## 4. Commands (values written to `REG_CMD`)

| Value | Name | Registers used | Behavior | STATUS | Reference |
| :--- | :--- | :--- | :--- | :--- | :--- |
| `0x00` | NOP | — | Does nothing | Unchanged | [io:822-823] |
| `0x01` | MODEL_UPLOAD | MODEL_ID, ARG_ADDR | Validates and copies in a model from RAM (§5.1), retaining it | OK / BADARG | [io:403-467] [r:580-615] |
| `0x02` | MODEL_FREE | MODEL_ID | Frees the model | Unchanged | [io:827-829] |
| `0x10` | MAT_IDENT | MAT_DST | Sets to the identity matrix | Unchanged | [r:392-400] |
| `0x11` | MAT_LOAD | MAT_DST, ARG_ADDR | Loads a 3×4 matrix (Q16.16 × 12) from RAM | OK / BADARG | [io:480-489] |
| `0x12` | MAT_STORE | MAT_DST, ARG_ADDR | Writes the matrix out to RAM | OK / BADARG | [io:491-505] |
| `0x13` | MAT_MUL | MAT_DST, MAT_SRC | `DST = DST ∘ SRC` (SRC applied first) | Unchanged | [r:414-436] |
| `0x14` | MAT_TRS | MAT_DST, ANGLE_X/Y/Z, TX/TY/TZ, SCALE | Builds a matrix from rotation, translation, and scale (§7.2) | OK | [io:507-514] |
| `0x15` | MAT_LOOKAT | MAT_DST, ARG_ADDR | Builds a view matrix from eye, at, up in RAM (Q16.16 × 9) (§7.3) | OK / BADARG | [io:516-525] |
| `0x16` | MAT_SET_VIEW | MAT_DST | Selects the view-matrix slot used for subsequent rendering | Unchanged | [r:538-542] |
| `0x17` | SET_PROJECTION | VP_CX, VP_CY, VP_DIST, NEAR | Sets projection. DIST=0 means 1.0; NEAR≦0 means 1 (the smallest Q16.16 unit) | OK | [io:527-532] [r:544-550] |
| `0x18` | SET_LIGHT | LIGHT_X/Y/Z, LIGHT_AMB | Sets the light (normalized; a zero vector becomes (0,0,-1)) | OK | [io:640-645] [r:636-649] |
| `0x19` | SET_FOG | FOG_COLOR, FOG_NEAR, FAR | Sets fog. Disabled when FAR ≦ FOG_NEAR | OK | [io:647-652] [r:651-656] |
| `0x20` | XFORM_POINTS | ARG_ADDR, ARG_ADDR2, ARG_COUNT | Transforms a list of world-space points into screen coordinates and writes them back to RAM (§5.4) | OK / BADARG | [io:657-690] [r:957-1000] |
| `0x30` | DRAW_MODEL | MODEL_ID, MAT_DST (+ common parameters) | Draws one instance using MAT_DST's matrix as the model matrix | OK / OVERFLOW | [io:567-583] |
| `0x31` | DRAW_LIST | ARG_ADDR, ARG_COUNT (+ common parameters) | Draws a batch from a draw-item array (§5.2) | OK / OVERFLOW / BADARG | [io:585-638] |
| `0x32` | DRAW_PRIMS | ARG_ADDR, ARG_COUNT | Enqueues a screen-space primitive array (§5.3) | OK / OVERFLOW / BADARG | [io:317-381] |
| `0x40` | CLEAR | VP_X/Y/W/H, CLEAR_COLOR, FLAGS | Starts a new frame (§6) | OK | [io:692-701] |
| `0x41` | PRESENT | — | Finalizes the frame currently being assembled (§6) | OK | [io:703-719] |
| `0x42` | FLUSH | — | Draws the finalized frame to the screen. Normally called by the emulator at the end of each frame | Unchanged | [io:749-787, 905-909] |
| `0x43` | CLOCK | — | Captures the emulated time (µs) into `REG_TIME_US` | Unchanged | [io:819-821] [g:129-135] |
| Other | — | — | — | BADARG | [io:881-883] |

**Common parameters** (DRAW_MODEL / DRAW_LIST): `COLOR_MOD`, `GLOBAL_ALPHA` (0 means 255), additive blending when `BLEND_MODE = 1`, wireframe via `FLAGS` bit3. [io:535-545]

**Address validation**: `ARG_ADDR` and similar must be even, and the entire array must fit within main RAM (`< 0xC00000`); otherwise the command does nothing and returns BADARG. [io:327-331, 394-401]

**Reading guest RAM**: the emulator's `MEM` stores bytes with the in-word byte order swapped, so 16-bit reads are taken directly from an even address, 8-bit reads use `a ^ 1`, and 32-bit values are assembled from two 16-bit reads. [io:13-19, 202-239]

## 5. Data formats in guest RAM (all big-endian)

### 5.1 Model (MODEL_UPLOAD)

| Part | Size | Fields | Reference |
| :--- | :--- | :--- | :--- |
| Header | 16 B | `magic` u32 = `'N3DM'` (`0x4E33444D`), `nverts` u16, `nfaces` u16, `radius` i16, `flags` u16 (bit0 = double-sided), `reserved` u32 | [io:115-125] [g:200-207] |
| Vertices | 6 B × nverts | `x, y, z` (i16, integer in model units) | [io:443-448] [g:209-211] |
| Faces | 18 B × nfaces | `nv` u8 (3 or 4), `fflags` u8 (bit0 emissive / bit1 additive / bit2 wireframe), `color` u16 (RGB565), `nx, ny, nz` i16 (Q1.14), `idx[4]` u16 | [io:450-460] [g:213-224] |

- Validation: BADARG and no upload occurs if the magic value is wrong, `nverts`/`nfaces` is 0 or exceeds 1024, the data would run past the end of RAM, a face's `nv` is outside 3–4, or a vertex index is out of range. [io:412-441] [r:590-598]
- The data is **copied** on upload. Subsequent 68k writes to RAM after upload are not reflected in rendering. [r:600-614]
- Valid model numbers are 0–127. `REG_MODEL_ID` is a u8, but values of 128 or above are ignored. [h:78] [r:564]
- `radius` and the face normals `nx/ny/nz` are retained but **not used for rendering** (see §7.5, §7.6). [r:554-560, 790-955]

### 5.2 Draw item (DRAW_LIST, 28 B)

| Offset | Type | Field | Content | Reference |
| :--- | :--- | :--- | :--- | :--- |
| +0 | u16 | `model_id` | Model number | [io:604] |
| +2 | u16 | `flags` | bit0: enabled (skipped if 0) / bit2: additive / bit3: wireframe | [io:605, 611-612, 628-631] [g:238-240] |
| +4, +6, +8 | u16 | `rx, ry, rz` | Rotation angles | [io:619] |
| +10 | u16 | `scale` | Q8.8 (0 means 1.0) | [io:621] |
| +12, +16, +20 | i32 | `tx, ty, tz` | World coordinates (Q16.16) | [io:620-621] |
| +24 | u16 | `color_mod` | `0xFFFF` = face color / otherwise = replaced by this color | [io:623] |
| +26 | u8 | `alpha` | 0 = use `GLOBAL_ALPHA` | [io:624-626] |
| +27 | u8 | `pad` | — | [g:235] |

The TRS matrix of §7.2 is built on the fly for each item (matrix slots are not touched). [io:618-621] [r:438-474]

### 5.3 Screen-space primitives (DRAW_PRIMS, 24 B)

| Offset | Type | Field | Content | Reference |
| :--- | :--- | :--- | :--- | :--- |
| +0 | u8 | `type` | 0 = polygon, 1 = line (treated as wireframe) | [io:344, 351-352] [g:106-107] |
| +1 | u8 | `nv` | Vertex count 2–4 (skipped if out of range) | [io:345, 349-350] |
| +2 | u16 | `color` | RGB565 | [io:356] |
| +4 | u8 | `flags` | bit1 additive / bit2 wireframe (internal flags bit4 no-Z-test / bit5 no-Z-write also pass through as-is) | [io:346] [h:27-30] |
| +5 | u8 | `alpha` | 0–255 (0 means not drawn) | [io:347] [r:264-266] |
| +6 | u16 | `z` | Depth key. **0 = no Z-test** (HUD/starfield); 1–65535, larger is closer. The same value is used for all vertices. Widened to the internal 24-bit key as `(z << 8) \| (z >> 8)` | [io:360-372] [g:119-120] |
| +8 | i16 × 4 | `x[4]` | Screen coordinates (integer) | [io:368] |
| +16 | i16 × 4 | `y[4]` | Screen coordinates (integer) | [io:369] |

No lighting, fog, or culling applies. These are enqueued as-is. [io:354-377]

### 5.4 Point-list transform (XFORM_POINTS)

- Input (12 B): `x, y, z` (i32, world-space Q16.16). Output (6 B): `sx, sy` (i16), `depth` (u16, 0 = in front of the near plane and not visible). This is the upper 16 bits of the internal 24-bit depth key; visible points are at least 1. [io:129-130] [g:398-405]
- Up to 2048 points. [io:131, 666]
- Transformed using the current view matrix and the projection from §7.4. Screen coordinates are clamped to ±16000 (saturating at the very edge of int16 would flip the sign if the caller adds 1). [r:957-1000] [h:117-119]

### 5.5 Matrix (MAT_LOAD / MAT_STORE)
A 3×4, row-major matrix, as 12 Q16.16 values. `m[0..2]` is the first row of the rotation part, `m[3]` is the X translation, and so on. [h:80-82]

## 6. Frame handling (CLEAR / PRESENT / FLUSH)

| Operation | Behavior | Reference |
| :--- | :--- | :--- |
| `CLEAR` | **Discards** the queue currently being assembled and starts a new frame. Captures the draw rectangle, clear color, and Z-enable (`FLAGS` bit1) at this point | [io:692-701] |
| Draw commands | DRAW_MODEL / DRAW_LIST / DRAW_PRIMS only enqueue (up to 2048) screen-space polygons that have already been transformed and shaded. **Nothing is drawn to the screen yet** | [io:137, 150, 553-565] |
| `PRESENT` | Copies the queue into the finalized frame and enters PRESENT mode. The queue's polygons are discarded (the draw rectangle is kept) | [io:703-719] |
| `FLUSH` (end of frame) | If in PRESENT mode, draws the finalized frame (**does not clear it**; the same image is redrawn every frame until the next PRESENT). If not in PRESENT mode, draws the queue currently being assembled, then empties it | [io:749-759] |

- A frame that is not displayed (frame skip) gets no FLUSH. In non-PRESENT mode the queue is emptied, as FLUSH would do (it is just not drawn).
- Lines that were drawn are redrawn by the emulator in the next frame (`TextDirtyLine`). N3D draws directly into the composited `ScrBuf`, so without this the previous frame's image would remain on unchanged lines.
- Reason for using PRESENT: to prevent the screen from flashing black when an empty queue gets drawn due to a mismatch between the game loop and the display frame. The same idea as the native sprite engine's `CTRL_PRESENT`. [io:153-157] [g:163-164]
- Order of the actual rendering (`draw_frame`): set the draw rectangle and Z-enable → reset counters to 0 → clear (even in a frame without CLEAR, the Z-buffer of the draw rectangle is cleared when Z is enabled) → draw polygons in queue order → finally draw bounding-box lines (for debugging) → update `POLY_COUNT`/`PIXEL_COUNT`. A frame with neither a clear nor polygons does nothing. [io:721-747]
- Drawing follows queue order exactly. There is no reordering (Z-sort); front/back relationships are resolved by the Z-buffer. [io:737-743]

## 7. Geometry processing

### 7.1 Fixed-point conventions
The rotation and translation parts of matrices use Q16.16; model vertices are integer int16 values. The transform is `cam = m0·vx + m1·vy + m2·vz + m3`. [r:335-344] Products are computed in 64-bit and saturated to the int32 range. [r:658-665]

### 7.2 TRS matrix (MAT_TRS and draw items)
- Angles are 16-bit, with a full turn equal to 65536. sin is looked up from a 4096-entry table (indexed by the upper 12 bits of the angle); cos is sin of angle + `0x4000`. [r:351-375]
- Rotation order is **R = Rz · Ry · Rx** (applied in the order X → Y → Z). [r:452-466]
- Scale is converted from Q8.8 to Q16.16 and multiplied into the 9 elements of the rotation part (isotropic scaling only). 0 means 1.0. [r:450, 468-473]

### 7.3 LookAt (MAT_LOOKAT)
- Computed in double-precision floating point. `f = normalize(at − eye)`, `r = normalize(up × f)`, `u = f × r`. The matrix rows are r, u, f, and the translation is `−(row · eye)`. [r:491-536]
- The camera faces +Z, and down on the screen is +Y. To make world "up" correspond to screen "up," set `up = (0, −1, 0)`. [r:506] [app:843] (The same explanation appears in the comment for `n3d_mat_lookat` in `n3d.h`.)

### 7.4 Projection and the depth key
- The model-view matrix (= view matrix ∘ model matrix) is built on the fly for each draw call. [r:805-817]
- Projection: `sx = cx + cam.x × dist / (cam.z × 256)` (Y likewise). 64-bit integer division (truncating toward zero); the result saturates at ±2^20 pixels (so an extremely small NEAR cannot make it wrap around). [r:677-682]
- Depth key: `(2^24 − 1) × near / cam.z` (24-bit, minimum 1). `2^24 − 1` if `cam.z ≦ near`. **Larger values are closer**. With the former 16-bit key and near = 1.0, depths beyond a few hundred units had only tens of distinct levels, causing Z-fighting in the distance. Since 1/z is linear in screen space, it can be interpolated directly. [r:667-675] [h:32-34]

### 7.5 Clipping and culling
- Vertices with `cam.z < near` are treated as not visible. A face is discarded if none of its vertices are visible, and clipped against a single near plane (Sutherland–Hodgman) if only some are visible. If the clipped result has fewer than 3 vertices, it is discarded. [r:819-877] [r:702-734]
- **Back-face culling**: the signed area `area2` is computed from all vertices after projection (shoelace formula, so a quad whose first 3 vertices are collinear is handled correctly). `area2 = 0` is discarded. If the draw is not wireframe, the model is not double-sided (`flags` bit0), and `area2 > 0`, the face is discarded. On screen (Y pointing down), **a counter-clockwise face is front-facing**. Normals are not used. [r:892-899]
- There is no view-frustum culling (`radius` is unused). Off-screen portions are clipped by the draw rectangle at rasterization time. [r:790-955]

### 7.6 Lighting (per-face flat shading)
- Emissive faces (`fflags` bit0) have brightness 255. [r:904-905]
- Otherwise: a normal is built from all camera-space vertices with Newell's method (the model's own normal is not used), oriented toward the visible side: it is flipped if its dot product with the vector from the camera (origin) to vertex 0 is positive (the sign of `nz` is not used, because under perspective a front-facing face near the screen edge can still have `nz > 0`). `d = −(n · L)` is clamped to ≥ 0, and `brightness = ambient + (255 − ambient) × d` (capped at 255). Computed in double-precision floating point. [r:906-928]
- Color: the face color is used when `COLOR_MOD = 0xFFFF`; otherwise the `COLOR_MOD` color is used. Each R/G/B component is then multiplied by `brightness / 255`. [r:930-932, 685-691]

### 7.7 Fog (per face)
When fog is enabled (`FAR > FOG_NEAR`), for the portion by which a face's average vertex z (the average of `cam.z >> 8`, then `<< 8`) exceeds `FOG_NEAR`, the color is blended toward the fog color by a fraction `t = (zavg − FOG_NEAR) × 255 / (FAR − FOG_NEAR)` (capped at 255). This is applied after lighting. [r:934-942, 693-700]

### 7.8 How draw flags are determined
A polygon's flags = common parameters / item flags | face-additive | face-wireframe. Polygons that are additive or have α < 255 **do not write to the Z-buffer** (so translucent objects do not occlude things behind them). [r:944-949]

## 8. Rasterization

### 8.1 Draw rectangle and clearing
- The draw rectangle is clamped to lie within the frame buffer. Not a single pixel is written outside this rectangle. [r:103-117] [h:57-58]
- Clearing fills the draw rectangle with the clear color, and, if Z is enabled, sets the Z-buffer over the same range to 0 (furthest).
- Even in a frame without CLEAR, if Z is enabled the Z-buffer of the draw rectangle is set to 0 before drawing (the color is not filled). Otherwise depths left from the previous frame would make objects that moved further away, and redraws of an already presented frame, fail the Z test. [r:119-139]
- The Z-buffer holds 24-bit depth keys in 32-bit entries, a fixed 800×600 allocation (the row stride is also fixed at 800). [r:25-30]

### 8.2 Polygon fill
- Not drawn if α ≦ 0. If the wireframe flag is set, a closed line connecting the vertices in order is drawn instead (§8.4). [r:263-277]
- **Vertical direction**: the **half-open interval** `[ymin, ymax)` from the vertices' minimum Y to maximum Y is clipped to the draw rectangle and processed for each integer Y. [r:282-293]
- **Fill rule**: a pixel is filled when its center `(x + 0.5, y + 0.5)` is inside the polygon; points on the left/top edges are inside, points on the right/bottom edges are not. A pixel on an edge shared by two adjacent polygons is filled by exactly one of them, so translucent/additive polygons are not blended twice there. Vertex coordinates are integers, saturated to ±2^20 before drawing.
- **Edge intersections**: for each edge, an intersection is computed only when `y` falls within `[min(ya,yb), max(ya,yb))` (so a shared vertex is not counted twice). Edges are always evaluated from the upper vertex (`ya < yb`), so a neighbor holding the same edge in the opposite direction gets an identical intersection. `x = ax + (bx − ax) × (2(y − ya) + 1) / (2(yb − ya))` is computed in 16.16 (64-bit integer division, truncating toward zero). The depth key is interpolated with the same formula. The leftmost and rightmost intersections are taken. [r:297-316]
- **Horizontal direction**: the pixels whose center `x + 0.5` lies in `[xl, xr)` are filled, i.e. `ceil(xl − 0.5)` to `ceil(xr − 0.5) − 1`. The former span `[xl, xr + 1)` also filled the right-edge pixel, so shared edges were drawn twice (for example a rectangle from x = 10 to 20 is now 10 pixels wide instead of 11). [r:320] [h:36-39]
- Targets are convex polygons (up to 8 vertices). [h:23-24, 66-67]

### 8.3 Spans and the Z-test
- The depth key at the first pixel center is `izl + (izr − izl) × (x0 + 0.5 − xl) / (xr − xl)`, and the increment `(izr − izl) × 2^32 / (xr − xl)` (both 16.16, 64-bit integers) is added one pixel at a time. The portion clipped off at the left edge of the draw rectangle uses the same formula. Within the value ranges (|x| ≦ 2^20, depth < 2^24) every intermediate value fits in int64. [r:156-166]
- The Z-test is performed only when Z is enabled, the polygon does not have the "no Z-test" flag, and y < 600. The condition is **depth key > Z-buffer** (equal values fail the test). If it passes, the color is written, and the Z-buffer is updated unless "no Z-write" is set. [r:168-199]
- When the Z-test is not performed, an opaque pixel is written as-is, otherwise it is composited; the Z-buffer is left untouched either way. [r:176-187]

### 8.4 Lines
Clipped against the draw rectangle (Liang–Barsky, double-precision) and then drawn with Bresenham's algorithm. Each pixel is composited on write; neither Z-test nor Z-write is performed. [r:202-253]

### 8.5 Compositing (RGB565)
| Condition | Result | Reference |
| :--- | :--- | :--- |
| Normal and α ≧ 255 | src | [r:48-49] |
| α ≦ 0 | dst | [r:50-51] |
| Additive | each channel `dst + src × α / 255` (capped at 31 for R,B and 63 for G) | [r:56-62] |
| Normal | each channel `(src × α + dst × (255 − α)) / 255` | [r:63-67] |

All division truncates toward zero.

## 9. Limits

| Item | Value | Reference |
| :--- | :--- | :--- |
| Polygons per frame (queue) | 2048 | [io:137] |
| Number of models | 128 (numbers 0–127) | [h:78] |
| Vertices / faces per model | 1024 / 1024 (`N3D_MAX_MODEL_VERTS` / `N3D_MAX_MODEL_FACES`; larger models are rejected) | [io:387-388] [r:619] |
| Matrix slots | 16 | [h:77] |
| Vertices per polygon (after clipping) | 8 | [h:23-24] |
| Points for XFORM_POINTS | 2048 | [io:131] |
| Z-buffer | 800×600 × 32bit (24-bit depth keys) | [r:28-30] |
| Screen-coordinate clamp (XFORM_POINTS) | ±16000 | [h:119] |

## 10. Usage example (3D shooter demo)

| Stage | Processing | Reference |
| :--- | :--- | :--- |
| At startup | Sets the screen to 256×256 / 65536 colors, and sets the draw rectangle, projection, Z-enable, lighting, fog, and default color/alpha | [app:804-816] |
| At startup | Uploads models by number via `n3d_model_upload` | [app:297-303] |
| Every frame | `n3d_mat_lookat(1)` → `n3d_mat_trs(2, aim & roll)` → `n3d_mat_mul(2, 1)` → `n3d_set_view(2)` → `n3d_mat_store(2)` (each row of the matrix is used as a bullet's direction) | [app:845-853] |
| Every frame | `n3d_clear` → the starfield is converted to screen coordinates with `n3d_xform_points` and enqueued as points | [app:1024-1027] |
| Every frame | Up to 96 items (enemies, bullets, etc.) are passed in a single `n3d_draw_list` call | [app:331-332, 1093] |
| Every frame | The HUD is drawn via `n3d_draw_prims` as depth-0 primitives → `n3d_present` | [app:1192-1193] |

**Measured performance** (emulator on a host PC; real-hardware equivalent needs 55fps): 150fps at 1,434 faces / 341,000 pixels (about 6 full repaints of a 256×256 area). The sample demo's converted 3D models total 49, with 568 faces combined. [plan:383-394] [plan:4]

## 11. Discrepancies between the early design notes (PORT_PLAN.md) and the code

The code is authoritative. Serenity's implementation follows the code, not the early design notes.

| Item | Early design notes | Actual code | Reference |
| :--- | :--- | :--- | :--- |
| `REG_STATUS` bits | bit0 busy / bit1 success / bit2 overflow | `0x0001` OK / `0x0002` OVERFLOW / `0x0004` BADARG (no busy bit) | [plan:60] [io:106-108] |
| Z-buffer size | 256×256 (128KB) | 800×600 | [plan:144] [r:28-30] |
| Culling | Frustum culling via bounding sphere + back-face culling via face normals | No frustum culling. Back faces determined by post-projection area | [plan:146] [r:892-899] |
| XFORM_POINTS output destination | Written back into the same array | A separate array at `REG_ARG_ADDR2` | [plan:95] [io:657-690] |

### 11.1 Implementation notes (behavior readable from the code)
- If the queue fills up mid-way through DRAW_LIST, processing stops there and OVERFLOW is returned. Items enqueued up to that point remain. [io:613-616]
- If space runs out partway through a single model, only the faces that fit are enqueued, and **OVERFLOW is not returned**. [r:839] [io:559-564]
- Commands that do not update STATUS (NOP / MODEL_FREE / MAT_IDENT / MAT_MUL / MAT_SET_VIEW / FLUSH / CLOCK) leave the STATUS of the previous command in place. [io:818-884]
- The additive bit (bit2) of a draw item is checked directly against the literal `0x04` on the io side rather than via a named constant (the guest side calls it `N3D_ITEM_ADD`). [io:630] [g:239]
- LookAt, lighting, and line clipping use double-precision floating point; everything else uses integers. [r:491-536, 906-928, 214-233]

---

# Part 2: Proposed Implementation for Serenity (no code backing, unverified)

> [!WARNING]
> From here on, this is a **proposal** for how to realize Part 1's behavior on X68030 Serenity (Musashi on ARM + FPGA). There is no corresponding code in px68k. All figures are estimates.

## 12. Premise

- In px68k, the "host" performs both geometry (§7) and rasterization (§8). In Serenity, the host's role will be split between **ARM (HPS)** and the **FPGA**.
- The behavior as seen from the 68k (the registers, commands, data formats, and frame handling in §3–§6) will be identical to N3D. This way, N3D-compatible applications run unchanged.

## 13. Comparison of division-of-labor options

| | Option A: geometry on ARM, rasterization on FPGA | Option B: everything on ARM (software) | Option C: everything on FPGA |
| :--- | :--- | :--- | :--- |
| What ARM does | Register interpretation, model storage, matrices, transforms, clipping, culling, lighting, fog (§3–§7) | Option A + rasterization (§8) | Register interpretation only |
| What the FPGA does | Polygon rasterization, Z, compositing (§8) | None | All of §7 and §8 |
| Fidelity to px68k | §7 is easy to match since `native_3d.c` can be reused as-is. §8 requires reproducing the same integer arithmetic on the FPGA | Matches exactly, since `native_3d.c` is used as-is | Hard to match exactly, since LookAt's and lighting's double-precision arithmetic must be replaced with fixed-point |
| Load | Geometry is only a few hundred to 2048 faces per frame, so expected to be light on ARM. The part proportional to pixel count runs on the FPGA | ARM bears the part proportional to pixel count, competing with Musashi for the CPU | Larger FPGA circuit size (needs dividers / floating-point-equivalent logic) |
| Role | Implemented in Phase 3 | The Phase 2 reference implementation (used for validation) | The goal; adopted if circuit headroom remains after Phase 1's compositing results |

## 14. Details of Option A

### 14.1 Processing flow

```mermaid
flowchart LR
    subgraph G68["68k program (Musashi)"]
        APP["Places models/matrices/draw lists in RAM<br/>and writes to 0xEB5000"]
    end
    subgraph ARM["ARM (N3D emulation)"]
        IO["Register interpretation (equivalent to native_3d_io.c)"]
        GEO["Transform/clip/cull/shade<br/>(equivalent to native_3d.c §7)"]
        PQ["Finalized polygon list<br/>(DDR3)"]
    end
    subgraph FPGA["FPGA (Olivia)"]
        RAS["Polygon rasterizer + Z + compositing<br/>(equivalent to native_3d.c §8)"]
    end
    FB[("Frame buffer (DDR3)")]
    APP --> IO --> GEO --> PQ
    PQ -- "end of frame (FLUSH)" --> RAS --> FB
```

- Between CLEAR and PRESENT, ARM writes to DDR3 the polygons that have already been processed through §7 (equivalent to `N3DPoly`: up to 8 vertices of x, y, depth key, color, alpha, flags).
- At the end-of-frame FLUSH, the FPGA reads the finalized list and rasterizes it. If in PRESENT mode with no new PRESENT, the same list is drawn again (same as §6).
- Data volume: 2048 polygons × about 110 bytes ≈ 220KB/frame. A small figure relative to DDR3 bandwidth (estimate).

### 14.2 Layer order
As with px68k, drawing at the end of each frame proceeds in the order "captured X68000 screen → Olivia (N3D) → Sylvia," into the same frame buffer (same as §2.1). If processed using the same 16-line bands as Sylvia's band renderer, a band can be read once, drawn in the order Olivia → Sylvia, and written back once.

### 14.3 Z-buffer
- px68k allocates 800×600, but in practice only the draw-rectangle area is needed.
- With band processing, the Z-buffer only needs to be held on-chip for the size of one band (e.g., width 768 × 16 lines × 24bit ≈ 295Kbit ≈ 29 M10K blocks; 10 blocks for a width of 256, with the same 24-bit depth key as px68k). There would be no need to place the Z-buffer in DDR3 (estimate).
- This requires sorting polygons by band. Draw order (queue order) must still be preserved within a band ("drawn in enqueued order," per §6).

### 14.4 Notes for achieving pixel-exact matching with px68k
| Item | Note | Part 1 reference |
| :--- | :--- | :--- |
| Edge intersections | Evaluate from the upper vertex and compute the 16.16 value at the row center (`y + 0.5`) with truncate-toward-zero division. When reproducing it with a per-line increment (quotient and remainder), be careful with rounding of negative values | §8.2 |
| Vertical range | The half-open interval `[ymin, ymax)`, sampled at the row center `y + 0.5` | §8.2 |
| Horizontal range | `ceil(xl − 0.5)` to `ceil(xr − 0.5) − 1` (pixel centers in `[xl, xr)`) | §8.2 |
| Depth-key interpolation | 24-bit. Division per edge vertically, a 16.16 increment horizontally. The first pixel and the left-clipped portion use the same formula | §8.2, §8.3 |
| Z-test | Passes on "greater than" (equal values fail) | §8.3 |
| Compositing | `/255` is truncating integer division (do not approximate) | §8.5 |
| Draw order | Exactly queue order. Lines (bounding box) are drawn last | §6 |

### 14.5 FPGA-side estimate (unverified)
| Block | ALM | M10K | DSP | Notes |
| :--- | :--- | :--- | :--- | :--- |
| Polygon-list ingestion / band sorting | ~800 | 4 | 0 | |
| Edge increment computation (8 edges) and span generation | ~1,200 | 0 | 2 | Initial per-edge values could also be computed by ARM and passed in |
| Z-test / Z-buffer (per band) | ~400 | 10-29 | 0 | Depends on the width of the draw rectangle (24-bit) |
| Compositing (normal / additive, `/255`) | ~600 | 0 | 3 | |
| **Total** | **~3,000** | **~14-33** | **~5** | Includes lines (Bresenham) |

Performance: at 100MHz and an average of 0.5 pixel/clock, about 900,000 pixels can be processed per frame (~18ms). This gives roughly 2.6x headroom over the largest measured figure of 340,000 pixels/frame (estimate).

### 14.6 Open issues
1. Whether the initial per-edge values (intersection quotient and remainder) are computed by ARM and passed in, or divided by the FPGA.
2. FLUSH timing: whether to integrate it into the same band processing as Sylvia after capture completes, or keep it as a separate pass.
3. Screen width: the sample 3D demo is 256×256. Whether to also support higher-resolution modes such as a width of 768.
4. The cost of Musashi writing to the MMIO one byte at a time. N3D's policy of "place an array in RAM and pass only the address" remains valid on Serenity as well, but the ARM-side logic that reads RAM runs on the same CPU as Musashi.

## 15. Outside Olivia's scope (other functionality)

- **Native Grp (`0xEB6000`)**: a feature that writes one line of GVRAM out to the screen buffer. A separate feature from N3D; since no application uses it, **it is not implemented in Serenity**.
- **Native sprite (`0xEB7000`)**: Sylvia. [Sylvia_Sprite_Engine_Spec.en.md](Sylvia_Sprite_Engine_Spec.en.md)

## 16. Appendix: related files

- Overall system specification: [X68030_Serenity_Spec.en.md](X68030_Serenity_Spec.en.md)
- Sprite engine specification: [Sylvia_Sprite_Engine_Spec.en.md](Sylvia_Sprite_Engine_Spec.en.md)
- Core implementation: [native_3d_io.c](px68k-libretro/x68k/native_3d_io.c), [native_3d.c](px68k-libretro/libretro/native_3d.c), [native_3d.h](px68k-libretro/libretro/native_3d.h)
- MCP L3 diagnostic tool (`x68k_n3d`): [windows/arcl_l3.c](windows/arcl_l3.c)
- Example guest-side sample layout: `tri.c` (screen-space primitives), `cube.c` (model / `DRAW_MODEL`), `stress3d.c` (stress test), `viewer.c` (model viewer), `n3dconv.py` / `scene_build.py` (model conversion scripts)
