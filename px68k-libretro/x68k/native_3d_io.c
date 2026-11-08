/*
 * N3D I/O — メモリマップされた 3D エンジンインタフェース
 *
 * アドレス範囲: 0xeb5000 - 0xeb5fff
 *   0xeb6000 = ネイティブ Grp、0xeb7000 = ネイティブスプライト、
 *   0xeb8000 以降 = BG RAM なので、その手前の空き頁を使う。
 *
 * 設計の要点（ここを外すと性能が出ない）:
 *   1 バイトの MMIO 書き込みごとに C68K のメモリコールバックが走るため、
 *   頂点や行列を 1 ワードずつレジスタに流してはいけない。ゲストは配列を
 *   RAM に作り、そのアドレスを REG_ARG_ADDR に 1 回書くだけにする。
 *
 * ゲスト RAM の並び:
 *   MEM はリトルエンディアンホスト上ではワード内でバイトが入れ替わって
 *   格納される (mem_wrap.c の MEM[addr ^ 1])。したがって
 *     - 偶数アドレスの 16bit は *(uint16_t*)(MEM+a) でそのまま読める
 *     - 8bit は MEM[a ^ 1]
 *     - 32bit は 16bit を 2 回読んで組む
 *   下の g_read8/16/32 に閉じ込めてある。
 *
 * P1 の実装範囲: 画面座標で渡された凸ポリゴンの描画、クリア、
 * present/flush のフレーム確定。行列とモデルは P2、Z バッファと
 * シェーディングは P3。
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <time.h>
#include "common.h"
#include "../libretro/native_3d.h"
#include "../libretro/windraw.h"
#include "../libretro/state.h"
#include "../libretro/state_inline.h"

#define NATIVE_3D_IO_BASE  0xeb5000
#define NATIVE_3D_IO_SIZE  0x1000

/* --- レジスタオフセット ------------------------------------------------- */
#define REG_CMD           0x000  /* u8  書き込みでコマンド実行 */
#define REG_STATUS        0x002  /* u16 RO */
#define REG_ARG_ADDR      0x004  /* u32 ゲスト RAM 上の引数ポインタ */
#define REG_ARG_COUNT     0x008  /* u16 要素数 */
#define REG_MODEL_ID      0x00a  /* u8  (P2) */
#define REG_MAT_DST       0x00c  /* u8  (P2) */
#define REG_MAT_SRC       0x00d  /* u8  (P2) */
#define REG_ANGLE_X       0x00e  /* u16 (P2) */
#define REG_ANGLE_Y       0x010
#define REG_ANGLE_Z       0x012
#define REG_TX            0x014  /* i32 Q16.16 (P2) */
#define REG_TY            0x018
#define REG_TZ            0x01c
#define REG_SCALE         0x020  /* u16 Q8.8 (P2) */
#define REG_VP_CX         0x022  /* u16 投影中心 (P2) */
#define REG_VP_CY         0x024
#define REG_VP_DIST       0x026  /* u16 焦点距離 Q8.8 (P2) */
#define REG_VP_W          0x028  /* u16 描画矩形 */
#define REG_VP_H          0x02a
#define REG_NEAR          0x02c  /* u32 (P3) */
#define REG_FAR           0x030
#define REG_LIGHT_X       0x034  /* i16 (P3) */
#define REG_LIGHT_Y       0x036
#define REG_LIGHT_Z       0x038
#define REG_LIGHT_AMB     0x03a  /* u8  (P3) */
#define REG_FOG_COLOR     0x03c  /* u16 (P3) */
#define REG_CLEAR_COLOR   0x03e  /* u16 */
#define REG_FLAGS         0x040  /* u16 */
#define REG_GLOBAL_ALPHA  0x042  /* u8  (P3) */
#define REG_BLEND_MODE    0x043  /* u8  (P3) */
#define REG_POLY_COUNT    0x044  /* u32 RO */
#define REG_PIXEL_COUNT   0x048  /* u32 RO */
#define REG_VP_X          0x04c  /* u16 描画矩形の原点 */
#define REG_VP_Y          0x04e
#define REG_COLOR_MOD     0x050  /* u16 0xffff = モデルの面色をそのまま使う */
#define REG_FOG_NEAR      0x054  /* u32 Q16.16。ここから先が霞み始める */
#define REG_ARG_ADDR2     0x058  /* u32 出力先ポインタ (XFORM_POINTS) */

#define REG_TIME_US       0x05c  /* u32 RO, latched by CMD_CLOCK */
#define REG_DEBUG         0x060  /* u16: wireframe / bounds */
#define CMD_CLOCK         0x43

/* --- コマンド ----------------------------------------------------------- */
#define CMD_NOP           0x00
#define CMD_MODEL_UPLOAD  0x01  /* ゲスト RAM のモデル blob を取り込む */
#define CMD_MODEL_FREE    0x02
#define CMD_MAT_IDENT     0x10
#define CMD_MAT_LOAD      0x11  /* RAM の 3x4 Q16.16 を MAT_DST へ */
#define CMD_MAT_STORE     0x12  /* MAT_DST を RAM へ */
#define CMD_MAT_MUL       0x13  /* MAT_DST = MAT_DST ∘ MAT_SRC */
#define CMD_MAT_TRS       0x14  /* 角度・平行移動・スケールから組む */
#define CMD_MAT_LOOKAT    0x15  /* RAM の eye/at/up 9 個から */
#define CMD_MAT_SET_VIEW  0x16  /* 以後の描画で使うビュー行列 */
#define CMD_SET_PROJECTION 0x17 /* VP_CX/CY/DIST/NEAR を反映 */
#define CMD_SET_LIGHT     0x18  /* LIGHT_X/Y/Z, LIGHT_AMB を反映 */
#define CMD_SET_FOG       0x19  /* FOG_COLOR, FOG_NEAR, FAR を反映 */
#define CMD_XFORM_POINTS  0x20  /* ワールド点列 → 画面座標 + 深度 */
#define CMD_DRAW_MODEL    0x30  /* MODEL_ID を MAT_DST の行列で 1 体 */
#define CMD_DRAW_LIST     0x31  /* RAM の描画アイテム配列をまとめて */
#define CMD_DRAW_PRIMS    0x32  /* 画面座標プリミティブ列を積む */
#define CMD_CLEAR         0x40  /* 新しいフレームを開始し、描画矩形を塗る */
#define CMD_PRESENT       0x41  /* ここまでを 1 フレーム分として確定 */
#define CMD_FLUSH         0x42  /* 確定済みフレームを実描画（通常はコアが呼ぶ）*/

/* --- ステータスビット --------------------------------------------------- */
#define ST_OK             0x0001
#define ST_OVERFLOW       0x0002
#define ST_BADARG         0x0004

/* --- ゲスト側プリミティブ (24 バイト、n3d.h と一致させること) ------------ */
#define PRIM_STRIDE       24
#define PRIM_TYPE_POLY    0
#define PRIM_TYPE_LINE    1

/* --- モデル blob (ゲスト RAM) ------------------------------------------ *
 *   ヘッダ 16 バイト: magic u32 'N3DM', nverts u16, nfaces u16,
 *                     radius i16, flags u16, reserved u32
 *   頂点   6 バイト x nverts: x,y,z (i16)
 *   面    18 バイト x nfaces: nv u8, fflags u8, color u16,
 *                             nx,ny,nz (i16), idx[4] (u16)
 * すべて偶数オフセットに 16bit が来るように並べてある。 */
#define MODEL_MAGIC       0x4e33444dUL   /* 'N3DM' */
#define MODEL_HDR_SIZE    16
#define MODEL_VERT_STRIDE 6
#define MODEL_FACE_STRIDE 18

/* --- 描画アイテム (ゲスト RAM, 28 バイト) ------------------------------ */
/* --- XFORM_POINTS の入出力 --------------------------------------------- */
#define POINT_IN_STRIDE   12   /* x,y,z (Q16.16) */
#define POINT_OUT_STRIDE   6   /* sx,sy (i16), depth (u16) */
#define POINT_MAX       2048

#define ITEM_STRIDE       28
#define ITEM_ENABLE       0x0001
#define ITEM_WIRE         0x0008

#define N3D_MAX_POLYS     2048

typedef struct {
    int      vp_x, vp_y, vp_w, vp_h;
    int      do_clear;
    int      z_enable;
    uint16_t clear_color;
    int      count;
} N3DFrame;

static uint8_t  g_regs[NATIVE_3D_IO_SIZE];

/* 組み立て中のフレーム */
static N3DPoly  g_queue[N3D_MAX_POLYS];
static N3DFrame g_queue_hdr;

/* 確定済みフレーム。
 * nspr と同じ理由でキューを直接 flush しない。ゲームループと表示フレームが
 * ずれた回にキューが空のまま flush されると、その回だけ何も出ずに黒く瞬く。
 * CMD_PRESENT を受けた分だけをこちらへ移し、FLUSH は常にこちらを描いて
 * クリアしない（次の PRESENT が来なければ前フレームを保持する）。 */
static N3DPoly  g_present[N3D_MAX_POLYS];
static N3DFrame g_present_hdr;
static int      g_uses_present;

/* Clock is emulated time, independent of wall time and CPU MHz.
 * Nanoseconds retain the fractional frame period. Telemetry uses host time
 * and is intentionally reset on load; it is not emulated machine state. */
static uint64_t g_time_ns;
static uint64_t g_present_seq, g_flushed_seq;
static N3DPerfState g_perf;
static uint64_t g_window_us, g_window_emu, g_window_count, g_last_update_us;

static uint64_t host_us(void)
{
#if defined(_MSC_VER)
    /* MSVC has no clock_gettime, and <windows.h> clashes with peace.h here.
     * C11 timespec_get is wall-clock, which is fine: host time only feeds
     * the telemetry above, never emulated state. */
    struct timespec ts;
    timespec_get(&ts, TIME_UTC);
    return (uint64_t)ts.tv_sec * 1000000 + ts.tv_nsec / 1000;
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000 + ts.tv_nsec / 1000;
#endif
}

static void reset_perf(void)
{
    memset(&g_perf, 0, sizeof(g_perf));
    g_window_us = g_last_update_us = 0;
    g_window_emu = g_window_count = 0;
}

void Native3DIO_Tick(double fps)
{
    if (fps > 1.0 && fps < 240.0)
        g_time_ns += (uint64_t)(1000000000.0 / fps + 0.5);
}

void Native3DIO_GetPerfState(N3DPerfState *out)
{
    *out = g_perf;
    out->debug_flags = ((unsigned)g_regs[REG_DEBUG] << 8) | g_regs[REG_DEBUG + 1];
    out->emulated_us = g_time_ns / 1000;
    if (g_last_update_us && host_us() - g_last_update_us > 1000000)
        out->update_fps = 0;
}

extern uint8_t *MEM;

/* --- ゲスト RAM アクセス ------------------------------------------------- */
static inline uint16_t g_read16(uint32_t a)
{
#ifdef MSB_FIRST
    return (uint16_t)((MEM[a] << 8) | MEM[a + 1]);
#else
    return *(const uint16_t *)(MEM + a);
#endif
}

static inline uint8_t g_read8(uint32_t a)
{
#ifdef MSB_FIRST
    return MEM[a];
#else
    return MEM[a ^ 1];
#endif
}

static inline uint32_t g_read32(uint32_t a)
{
    return ((uint32_t)g_read16(a) << 16) | g_read16(a + 2);
}

static inline void g_write16(uint32_t a, uint16_t v)
{
#ifdef MSB_FIRST
    MEM[a] = (uint8_t)(v >> 8);
    MEM[a + 1] = (uint8_t)v;
#else
    *(uint16_t *)(MEM + a) = v;
#endif
}

static inline void g_write32(uint32_t a, uint32_t v)
{
    g_write16(a, (uint16_t)(v >> 16));
    g_write16(a + 2, (uint16_t)v);
}

/* --- レジスタアクセス (シャドウはゲストのバイト順 = ビッグエンディアン) -- */
static inline uint16_t reg16(uint32_t off)
{
    return (uint16_t)((g_regs[off] << 8) | g_regs[off + 1]);
}

static inline uint32_t reg32(uint32_t off)
{
    return ((uint32_t)g_regs[off] << 24) | ((uint32_t)g_regs[off + 1] << 16) |
           ((uint32_t)g_regs[off + 2] << 8) | g_regs[off + 3];
}

static inline void set_reg32(uint32_t off, uint32_t v)
{
    g_regs[off + 0] = (uint8_t)(v >> 24);
    g_regs[off + 1] = (uint8_t)(v >> 16);
    g_regs[off + 2] = (uint8_t)(v >> 8);
    g_regs[off + 3] = (uint8_t)v;
}

static inline void set_reg16(uint32_t off, uint16_t v)
{
    g_regs[off + 0] = (uint8_t)(v >> 8);
    g_regs[off + 1] = (uint8_t)v;
}

/* --- 初期化 -------------------------------------------------------------- */
static void frame_reset(N3DFrame *f)
{
    f->vp_x = 0;
    f->vp_y = 0;
    f->vp_w = 0;
    f->vp_h = 0;
    f->do_clear = 0;
    f->z_enable = 1;
    f->clear_color = 0;
    f->count = 0;
}

void Native3DIO_Init(void)
{
    memset(g_regs, 0, sizeof(g_regs));
    memset(g_queue, 0, sizeof(g_queue));
    memset(g_present, 0, sizeof(g_present));
    frame_reset(&g_queue_hdr);
    frame_reset(&g_present_hdr);
    g_uses_present = 0;
    g_time_ns = g_present_seq = g_flushed_seq = 0;
    reset_perf();

    /* 既定値: 256x256 の左上原点、黒クリア */
    set_reg16(REG_VP_W, 256);
    set_reg16(REG_VP_H, 256);
    set_reg16(REG_COLOR_MOD, 0xffff);
    set_reg16(REG_FLAGS, 0x02);        /* Z バッファ既定で有効 */

    Native3D_Init();
}

void Native3DIO_Cleanup(void)
{
    Native3D_Cleanup();
}

/* --- コマンド処理 -------------------------------------------------------- */

/* 描画矩形レジスタを現在のフレームに取り込む */
static void frame_capture_viewport(N3DFrame *f)
{
    f->vp_x = (int)reg16(REG_VP_X);
    f->vp_y = (int)reg16(REG_VP_Y);
    f->vp_w = (int)reg16(REG_VP_W);
    f->vp_h = (int)reg16(REG_VP_H);
}

/* ゲスト RAM のプリミティブ列をキューに積む */
static void cmd_draw_prims(void)
{
    uint32_t addr  = reg32(REG_ARG_ADDR);
    uint32_t count = reg16(REG_ARG_COUNT);
    uint32_t i;

    if (count == 0)
        return;

    /* RAM 領域の外、または配列末尾がはみ出す指定は無視する */
    if (addr >= 0xc00000 || (addr & 1) ||
        (uint64_t)addr + (uint64_t)count * PRIM_STRIDE > 0xc00000ull) {
        set_reg16(REG_STATUS, ST_BADARG);
        return;
    }

    for (i = 0; i < count; i++) {
        uint32_t base = addr + i * PRIM_STRIDE;
        uint8_t  type, nv, flags, alpha;
        N3DPoly *poly;
        int      k;

        if (g_queue_hdr.count >= N3D_MAX_POLYS) {
            set_reg16(REG_STATUS, ST_OVERFLOW);
            return;
        }

        type  = g_read8(base + 0);
        nv    = g_read8(base + 1);
        flags = g_read8(base + 4);
        alpha = g_read8(base + 5);

        if (nv < 2 || nv > 4)
            continue;
        if (type == PRIM_TYPE_LINE)
            flags |= N3D_PF_WIRE;

        poly = &g_queue[g_queue_hdr.count];
        poly->nv    = nv;
        poly->color = g_read16(base + 2);
        poly->flags = flags;
        poly->alpha = alpha;

        /* 画面座標プリミティブの深度は面単位。
         * 0 は「深度を持たない」= Z テストなし（HUD・星空・P1 の tri.x）。
         * 1..65535 は深度キーで、値が大きいほど手前。 */
        {
            uint16_t depth = g_read16(base + 6);
            if (depth == 0)
                poly->flags |= N3D_PF_NOZTEST;
            for (k = 0; k < nv; k++) {
                poly->v[k].x = (int16_t)g_read16(base + 8 + k * 2);
                poly->v[k].y = (int16_t)g_read16(base + 16 + k * 2);
                poly->v[k].z = N3D_DEPTH16_TO_KEY(depth);   /* 16bit → 内部 24bit */
            }
        }
        for (k = nv; k < N3D_MAX_POLY_VERTS; k++) {
            poly->v[k].x = poly->v[k].y = poly->v[k].z = 0;
        }

        g_queue_hdr.count++;
    }

    set_reg16(REG_STATUS, ST_OK);
}

/* ---------------------------------------------------------------------- *
 * P2: モデル取り込みと行列コマンド
 * ---------------------------------------------------------------------- */

#define MODEL_MAX_VERTS N3D_MAX_MODEL_VERTS
#define MODEL_MAX_FACES N3D_MAX_MODEL_FACES

static N3DModelVert g_up_verts[MODEL_MAX_VERTS];
static N3DFace      g_up_faces[MODEL_MAX_FACES];

/* RAM 範囲の検査。len バイトが 12MB の RAM に収まり、偶数境界であること。 */
static int guest_range_ok(uint32_t addr, uint64_t len)
{
    if (addr & 1)
        return 0;
    if (addr >= 0xc00000)
        return 0;
    return (uint64_t)addr + len <= 0xc00000ull;
}

static void cmd_model_upload(void)
{
    uint32_t addr = reg32(REG_ARG_ADDR);
    int id = g_regs[REG_MODEL_ID];
    uint32_t magic, vbase, fbase;
    int nverts, nfaces, i, k;
    int16_t radius;
    uint16_t flags;

    if (!guest_range_ok(addr, MODEL_HDR_SIZE)) {
        set_reg16(REG_STATUS, ST_BADARG);
        return;
    }

    magic = g_read32(addr);
    if (magic != MODEL_MAGIC) {
        set_reg16(REG_STATUS, ST_BADARG);
        return;
    }

    nverts = g_read16(addr + 4);
    nfaces = g_read16(addr + 6);
    radius = (int16_t)g_read16(addr + 8);
    flags  = g_read16(addr + 10);

    if (nverts <= 0 || nverts > MODEL_MAX_VERTS ||
        nfaces <= 0 || nfaces > MODEL_MAX_FACES) {
        set_reg16(REG_STATUS, ST_BADARG);
        return;
    }

    vbase = addr + MODEL_HDR_SIZE;
    fbase = vbase + (uint32_t)nverts * MODEL_VERT_STRIDE;
    if (!guest_range_ok(addr, (uint64_t)MODEL_HDR_SIZE
                            + (uint64_t)nverts * MODEL_VERT_STRIDE
                            + (uint64_t)nfaces * MODEL_FACE_STRIDE)) {
        set_reg16(REG_STATUS, ST_BADARG);
        return;
    }

    for (i = 0; i < nverts; i++) {
        uint32_t o = vbase + (uint32_t)i * MODEL_VERT_STRIDE;
        g_up_verts[i].x = (int16_t)g_read16(o + 0);
        g_up_verts[i].y = (int16_t)g_read16(o + 2);
        g_up_verts[i].z = (int16_t)g_read16(o + 4);
    }

    for (i = 0; i < nfaces; i++) {
        uint32_t o = fbase + (uint32_t)i * MODEL_FACE_STRIDE;
        g_up_faces[i].nv     = g_read8(o + 0);
        g_up_faces[i].fflags = g_read8(o + 1);
        g_up_faces[i].color  = g_read16(o + 2);
        g_up_faces[i].nx     = (int16_t)g_read16(o + 4);
        g_up_faces[i].ny     = (int16_t)g_read16(o + 6);
        g_up_faces[i].nz     = (int16_t)g_read16(o + 8);
        for (k = 0; k < 4; k++)
            g_up_faces[i].idx[k] = g_read16(o + 10 + (uint32_t)k * 2);
    }

    /* 頂点番号の検査は Native3D_ModelSet が行う（範囲外なら 0 を返す）。 */
    if (Native3D_ModelSet(id, nverts, nfaces, g_up_verts, g_up_faces, radius, flags))
        set_reg16(REG_STATUS, ST_OK);
    else
        set_reg16(REG_STATUS, ST_BADARG);
}

/* RAM から Q16.16 を n 個読む */
static int read_fx_array(uint32_t addr, int32_t *out, int n)
{
    int i;
    if (!guest_range_ok(addr, (uint64_t)n * 4))
        return 0;
    for (i = 0; i < n; i++)
        out[i] = (int32_t)g_read32(addr + (uint32_t)i * 4);
    return 1;
}

static void cmd_mat_load(void)
{
    N3DMat m;
    if (read_fx_array(reg32(REG_ARG_ADDR), m.m, 12)) {
        Native3D_MatLoad(g_regs[REG_MAT_DST], &m);
        set_reg16(REG_STATUS, ST_OK);
    } else {
        set_reg16(REG_STATUS, ST_BADARG);
    }
}

static void cmd_mat_store(void)
{
    N3DMat m;
    uint32_t addr = reg32(REG_ARG_ADDR);
    int i;

    if (!guest_range_ok(addr, 12 * 4)) {
        set_reg16(REG_STATUS, ST_BADARG);
        return;
    }
    Native3D_MatStore(g_regs[REG_MAT_DST], &m);
    for (i = 0; i < 12; i++)
        g_write32(addr + (uint32_t)i * 4, (uint32_t)m.m[i]);
    set_reg16(REG_STATUS, ST_OK);
}

static void cmd_mat_trs(void)
{
    Native3D_MatTRS(g_regs[REG_MAT_DST],
                    reg16(REG_ANGLE_X), reg16(REG_ANGLE_Y), reg16(REG_ANGLE_Z),
                    (int32_t)reg32(REG_TX), (int32_t)reg32(REG_TY),
                    (int32_t)reg32(REG_TZ), reg16(REG_SCALE));
    set_reg16(REG_STATUS, ST_OK);
}

static void cmd_mat_lookat(void)
{
    int32_t v[9];
    if (read_fx_array(reg32(REG_ARG_ADDR), v, 9)) {
        Native3D_MatLookAt(g_regs[REG_MAT_DST], v);
        set_reg16(REG_STATUS, ST_OK);
    } else {
        set_reg16(REG_STATUS, ST_BADARG);
    }
}

static void cmd_set_projection(void)
{
    Native3D_SetProjection((int)reg16(REG_VP_CX), (int)reg16(REG_VP_CY),
                           reg16(REG_VP_DIST), (int32_t)reg32(REG_NEAR));
    set_reg16(REG_STATUS, ST_OK);
}

/* 現在のレジスタから描画の共通パラメータを取り出す */
static void draw_common(uint16_t *color_mod, uint8_t *alpha, uint8_t *flags)
{
    uint16_t f = reg16(REG_FLAGS);
    *color_mod = reg16(REG_COLOR_MOD);
    *alpha = g_regs[REG_GLOBAL_ALPHA] ? g_regs[REG_GLOBAL_ALPHA] : 255;
    *flags = 0;
    if (g_regs[REG_BLEND_MODE] == 1)
        *flags |= N3D_PF_ADD;
    if (f & 0x08)
        *flags |= N3D_PF_WIRE;
}

/* 組み立てたポリゴンをキューの末尾に積む */
static int queue_room(void)
{
    return N3D_MAX_POLYS - g_queue_hdr.count;
}

static int build_model(int id, const N3DMat *mm, uint16_t color,
                       uint8_t alpha, uint8_t flags)
{
    int count;
    if (reg16(REG_DEBUG) & N3D_DEBUG_WIRE)
        flags |= N3D_PF_WIRE;
    count = Native3D_BuildModelPolys(id, mm, color, alpha, flags,
                 &g_queue[g_queue_hdr.count], queue_room());
    if (reg16(REG_DEBUG) & N3D_DEBUG_BOUNDS)
        count += Native3D_BuildBoundsPolys(id, mm,
                 &g_queue[g_queue_hdr.count + count], queue_room() - count);
    return count;
}

static void cmd_draw_model(void)
{
    N3DMat mm;
    uint16_t color_mod;
    uint8_t alpha, flags;
    int n;

    if (queue_room() <= 0) {
        set_reg16(REG_STATUS, ST_OVERFLOW);
        return;
    }
    draw_common(&color_mod, &alpha, &flags);
    Native3D_MatStore(g_regs[REG_MAT_DST], &mm);
    n = build_model(g_regs[REG_MODEL_ID], &mm, color_mod, alpha, flags);
    g_queue_hdr.count += n;
    set_reg16(REG_STATUS, ST_OK);
}

static void cmd_draw_list(void)
{
    uint32_t addr  = reg32(REG_ARG_ADDR);
    uint32_t count = reg16(REG_ARG_COUNT);
    uint16_t g_color_mod;
    uint8_t  g_alpha, g_flags;
    uint32_t i;

    if (count == 0)
        return;
    if (!guest_range_ok(addr, (uint64_t)count * ITEM_STRIDE)) {
        set_reg16(REG_STATUS, ST_BADARG);
        return;
    }

    draw_common(&g_color_mod, &g_alpha, &g_flags);

    for (i = 0; i < count; i++) {
        uint32_t o = addr + i * ITEM_STRIDE;
        uint16_t model_id = g_read16(o + 0);
        uint16_t iflags   = g_read16(o + 2);
        N3DMat   mm;
        uint16_t cmod;
        uint8_t  alpha, flags;
        int      n;

        if (!(iflags & ITEM_ENABLE))
            continue;
        if (queue_room() <= 0) {
            set_reg16(REG_STATUS, ST_OVERFLOW);
            return;
        }

        Native3D_MakeTRS(&mm,
                         g_read16(o + 4), g_read16(o + 6), g_read16(o + 8),
                         (int32_t)g_read32(o + 12), (int32_t)g_read32(o + 16),
                         (int32_t)g_read32(o + 20), g_read16(o + 10));

        cmod  = g_read16(o + 24);
        alpha = g_read8(o + 26);
        if (alpha == 0)
            alpha = g_alpha;
        flags = g_flags;
        if (iflags & ITEM_WIRE)
            flags |= N3D_PF_WIRE;
        if (iflags & 0x04)
            flags |= N3D_PF_ADD;

        n = build_model(model_id, &mm, cmod, alpha, flags);
        g_queue_hdr.count += n;
    }

    set_reg16(REG_STATUS, ST_OK);
}

static void cmd_set_light(void)
{
    Native3D_SetLight((int16_t)reg16(REG_LIGHT_X), (int16_t)reg16(REG_LIGHT_Y),
                      (int16_t)reg16(REG_LIGHT_Z), g_regs[REG_LIGHT_AMB]);
    set_reg16(REG_STATUS, ST_OK);
}

static void cmd_set_fog(void)
{
    Native3D_SetFog(reg16(REG_FOG_COLOR),
                    (int32_t)reg32(REG_FOG_NEAR), (int32_t)reg32(REG_FAR));
    set_reg16(REG_STATUS, ST_OK);
}

static N3DPointIn  g_pt_in[POINT_MAX];
static N3DPointOut g_pt_out[POINT_MAX];

static void cmd_xform_points(void)
{
    uint32_t src = reg32(REG_ARG_ADDR);
    uint32_t dst = reg32(REG_ARG_ADDR2);
    uint32_t count = reg16(REG_ARG_COUNT);
    uint32_t i;

    if (count == 0)
        return;
    if (count > POINT_MAX ||
        !guest_range_ok(src, (uint64_t)count * POINT_IN_STRIDE) ||
        !guest_range_ok(dst, (uint64_t)count * POINT_OUT_STRIDE)) {
        set_reg16(REG_STATUS, ST_BADARG);
        return;
    }

    for (i = 0; i < count; i++) {
        uint32_t o = src + i * POINT_IN_STRIDE;
        g_pt_in[i].x = (int32_t)g_read32(o + 0);
        g_pt_in[i].y = (int32_t)g_read32(o + 4);
        g_pt_in[i].z = (int32_t)g_read32(o + 8);
    }

    Native3D_XformPoints(g_pt_in, g_pt_out, (int)count);

    for (i = 0; i < count; i++) {
        uint32_t o = dst + i * POINT_OUT_STRIDE;
        g_write16(o + 0, (uint16_t)g_pt_out[i].sx);
        g_write16(o + 2, (uint16_t)g_pt_out[i].sy);
        g_write16(o + 4, g_pt_out[i].depth);
    }

    set_reg16(REG_STATUS, ST_OK);
}

static void cmd_clear(void)
{
    frame_reset(&g_queue_hdr);
    frame_capture_viewport(&g_queue_hdr);
    /* REG_FLAGS bit1 = Z バッファ有効 */
    g_queue_hdr.z_enable = (reg16(REG_FLAGS) & 0x02) ? 1 : 0;
    g_queue_hdr.do_clear = 1;
    g_queue_hdr.clear_color = reg16(REG_CLEAR_COLOR);
    set_reg16(REG_STATUS, ST_OK);
}

static void cmd_present(void)
{
    if (g_present_seq != g_flushed_seq)
        g_perf.superseded++;
    g_present_seq++;
    g_perf.submitted++;
    g_uses_present = 1;
    if (g_queue_hdr.count > 0)
        memcpy(g_present, g_queue, (size_t)g_queue_hdr.count * sizeof(N3DPoly));
    g_present_hdr = g_queue_hdr;

    /* 次フレームの組み立てを始める。描画矩形とクリア指定は CMD_CLEAR が
     * 改めて設定するので、ここではポリゴンだけ捨てる。 */
    g_queue_hdr.count = 0;
    g_queue_hdr.do_clear = 0;
    set_reg16(REG_STATUS, ST_OK);
}

static void draw_frame(const N3DFrame *f, const N3DPoly *polys)
{
    int i;

    if (!f->do_clear && f->count == 0)
        return;

    if (f->vp_w > 0 && f->vp_h > 0)
        Native3D_SetViewport(f->vp_x, f->vp_y, f->vp_w, f->vp_h);

    Native3D_SetZEnable(f->z_enable);
    Native3D_ResetCounters();

    /* Z バッファはフレームごとに必ず最遠へ戻す。CLEAR (色の塗りつぶし) を
     * 使わないフレーム (背景に X68000 の画面を見せる用途) でも、前フレームの
     * 深度が残ると奥へ動いた物体が消える。PRESENT 済みフレームを描き直すとき
     * も、前回自分が書いた深度と等しくなって描かれなくなる。 */
    if (f->do_clear)
        Native3D_Clear(f->clear_color);
    else if (f->z_enable)
        Native3D_ClearZ();

    for (i = 0; i < f->count; i++)
        if (!(polys[i].flags & N3D_PF_NOZWRITE) || polys[i].nv != 2)
            Native3D_DrawPoly(&polys[i]);
    /* Bounds remain visible through later solid models. */
    for (i = 0; i < f->count; i++)
        if ((polys[i].flags & N3D_PF_NOZWRITE) && polys[i].nv == 2)
            Native3D_DrawPoly(&polys[i]);

    set_reg32(REG_POLY_COUNT, Native3D_GetPolyCount());
    set_reg32(REG_PIXEL_COUNT, Native3D_GetPixelCount());
}

static void cmd_flush(void)
{
    uint64_t start = host_us();
    int fresh = g_uses_present && g_present_seq != g_flushed_seq;
    if (g_uses_present) {
        draw_frame(&g_present_hdr, g_present);
    } else {
        draw_frame(&g_queue_hdr, g_queue);
        g_queue_hdr.count = 0;
        g_queue_hdr.do_clear = 0;
    }
    g_perf.raster_ms = (host_us() - start) / 1000.0;
    if (g_perf.raster_ms > g_perf.max_raster_ms)
        g_perf.max_raster_ms = g_perf.raster_ms;
    if (fresh) {
        uint64_t emu = g_time_ns / 1000;
        g_flushed_seq = g_present_seq;
        g_perf.displayed++;
        if (g_last_update_us) {
            g_perf.last_interval_ms = (start - g_last_update_us) / 1000.0;
            if (g_perf.last_interval_ms > g_perf.max_interval_ms)
                g_perf.max_interval_ms = g_perf.last_interval_ms;
        }
        g_last_update_us = start;
        if (!g_window_us) {
            g_window_us = start;
            g_window_emu = emu;
            g_window_count = g_perf.displayed;
        } else if (start - g_window_us >= 500000) {
            uint64_t count = g_perf.displayed - g_window_count;
            g_perf.update_fps = count * 1000000.0 / (start - g_window_us);
            g_perf.emulated_fps = emu > g_window_emu ?
                count * 1000000.0 / (emu - g_window_emu) : 0;
            g_window_us = start;
            g_window_emu = emu;
            g_window_count = g_perf.displayed;
        }
    }
}

/* --- MMIO ---------------------------------------------------------------- */
uint8_t FASTCALL Native3DIO_Read(uint32_t adr)
{
    uint32_t offset = adr - NATIVE_3D_IO_BASE;

    if (offset >= NATIVE_3D_IO_SIZE)
        return 0xff;

    return g_regs[offset];
}

void FASTCALL Native3DIO_Write(uint32_t adr, uint8_t data)
{
    uint32_t offset = adr - NATIVE_3D_IO_BASE;

    if (offset >= NATIVE_3D_IO_SIZE)
        return;

    /* 読み取り専用レジスタは書かせない */
    if ((offset >= REG_STATUS && offset < REG_STATUS + 2) ||
        (offset >= REG_POLY_COUNT && offset < REG_PIXEL_COUNT + 4) ||
        (offset >= REG_TIME_US && offset < REG_TIME_US + 4))
        return;

    g_regs[offset] = data;

    if (offset != REG_CMD)
        return;

    switch (data) {
    case CMD_CLOCK:
        set_reg32(REG_TIME_US, (uint32_t)(g_time_ns / 1000));
        break;
    case CMD_NOP:
        break;
    case CMD_MODEL_UPLOAD:
        cmd_model_upload();
        break;
    case CMD_MODEL_FREE:
        Native3D_ModelFree(g_regs[REG_MODEL_ID]);
        break;
    case CMD_MAT_IDENT:
        Native3D_MatIdent(g_regs[REG_MAT_DST]);
        break;
    case CMD_MAT_LOAD:
        cmd_mat_load();
        break;
    case CMD_MAT_STORE:
        cmd_mat_store();
        break;
    case CMD_MAT_MUL:
        Native3D_MatMul(g_regs[REG_MAT_DST], g_regs[REG_MAT_SRC]);
        break;
    case CMD_MAT_TRS:
        cmd_mat_trs();
        break;
    case CMD_MAT_LOOKAT:
        cmd_mat_lookat();
        break;
    case CMD_MAT_SET_VIEW:
        Native3D_SetViewMatrix(g_regs[REG_MAT_DST]);
        break;
    case CMD_SET_PROJECTION:
        cmd_set_projection();
        break;
    case CMD_SET_LIGHT:
        cmd_set_light();
        break;
    case CMD_SET_FOG:
        cmd_set_fog();
        break;
    case CMD_XFORM_POINTS:
        cmd_xform_points();
        break;
    case CMD_DRAW_MODEL:
        cmd_draw_model();
        break;
    case CMD_DRAW_LIST:
        cmd_draw_list();
        break;
    case CMD_DRAW_PRIMS:
        cmd_draw_prims();
        break;
    case CMD_CLEAR:
        cmd_clear();
        break;
    case CMD_PRESENT:
        cmd_present();
        break;
    case CMD_FLUSH:
        cmd_flush();
        break;
    default:
        set_reg16(REG_STATUS, ST_BADARG);
        break;
    }

    g_regs[REG_CMD] = CMD_NOP;
}

/* ARCL の x68k_n3d ツールが読む、フレーム側の状態。 */
void Native3DIO_GetFrameState(int *queue_count, int *present_count,
                              int *uses_present, int *do_clear,
                              unsigned *clear_color,
                              unsigned long *poly_count,
                              unsigned long *pixel_count)
{
    if (queue_count)  *queue_count  = g_queue_hdr.count;
    if (present_count) *present_count = g_present_hdr.count;
    if (uses_present) *uses_present = g_uses_present;
    if (do_clear)     *do_clear     = g_present_hdr.do_clear;
    if (clear_color)  *clear_color  = g_present_hdr.clear_color;
    if (poly_count)   *poly_count   = reg32(REG_POLY_COUNT);
    if (pixel_count)  *pixel_count  = reg32(REG_PIXEL_COUNT);
}

/* コアのフレーム末から呼ばれる（windraw.c）。nspr の flush より先に呼ぶこと。*/
void Native3DIO_FlushQueue(void)
{
    cmd_flush();
}

/* 表示しないフレーム (フレームスキップ) の末尾 (libretro.c)。FLUSH が来ないので、
 * PRESENT 未使用モードでは FLUSH と同じくキューを空にする (描かないだけ)。 */
void Native3DIO_SkipFrame(void)
{
    if (!g_uses_present) {
        g_queue_hdr.count = 0;
        g_queue_hdr.do_clear = 0;
    }
}

#ifdef USE_NATIVE_3D_IO
/*
 * セーブステート。
 * 時刻と両キューを保存する。CPU は描画リストの組み立て途中でも止まるので、
 * 確定済みフレームだけでは復元後の最初の PRESENT が欠ける。
 * 行列レジスタ・投影・ライト・フォグ・モデルも保存する (native_3d.c の
 * Native3D_SaveGeometry)。Z バッファは毎フレーム描画前に消すので保存しない。
 */
static uint8_t g_geom_state_buf[N3D_GEOM_STATE_SIZE];

static void clamp_frame(N3DFrame *f)
{
    if (f->count < 0 || f->count > N3D_MAX_POLYS)
        f->count = 0;
}

int Native3DIO_StateAction(StateMem *sm, int load, int data_only)
{
    int ok;
    SFORMAT StateRegs[] = {
        SFARRAYN(g_regs, NATIVE_3D_IO_SIZE, "N3DRegs"),
        SFVARN(g_uses_present, "N3DUsesPresent"),
        SFARRAYN(&g_present_hdr, (uint32_t)sizeof(N3DFrame), "N3DFrameHdr"),
        SFARRAYN(g_present, (uint32_t)(N3D_MAX_POLYS * sizeof(N3DPoly)), "N3DFrame"),
        SFVARN(g_time_ns, "N3DTimeNS"),
        SFVARN(g_present_seq, "N3DPresentSeq"),
        SFVARN(g_flushed_seq, "N3DFlushedSeq"),
        SFARRAYN(&g_queue_hdr, (uint32_t)sizeof(N3DFrame), "N3DQueueHdr"),
        SFARRAYN(g_queue, (uint32_t)sizeof(g_queue), "N3DQueue"),
        SFARRAYN(g_geom_state_buf, (uint32_t)sizeof(g_geom_state_buf), "N3DGeometry"),
        SFEND
    };

    if (!load)
        Native3D_SaveGeometry(g_geom_state_buf, sizeof(g_geom_state_buf));
    else
        memset(g_geom_state_buf, 0, 4);   /* 旧ステートに無ければ現状維持 */

    ok = PX68KSS_StateAction(sm, load, data_only, StateRegs, "X68K_N3DIO", false);
    if (load) {
        if (ok)
            Native3D_LoadGeometry(g_geom_state_buf, sizeof(g_geom_state_buf));
        clamp_frame(&g_queue_hdr);
        clamp_frame(&g_present_hdr);
        reset_perf();
    }
    return ok;
}
#endif
