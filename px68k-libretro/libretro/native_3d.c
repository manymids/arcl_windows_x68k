/*
 * N3D — ネイティブ 3D 描画システム（ラスタライザ）
 *
 * P1: 画面座標で渡された凸ポリゴンの塗りつぶしと線分。
 *     行列・Z バッファ・シェーディングは P2/P3 で足す。
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>

#include "common.h"
#include "native_3d.h"

static FrameBuffer g_fb = { NULL, 0, 0, 0 };

/* 描画矩形（フレームバッファ内に必ず収まるようクランプ済みの値を持つ） */
static int g_vp_x0, g_vp_y0, g_vp_x1, g_vp_y1;

static uint32_t g_poly_count;
static uint32_t g_pixel_count;

/* 書き換えた行範囲 [g_touch_y0, g_touch_y1)。nspr と同じく、ScrBuf の
 * 描き直されない行に前フレームの絵が残らないよう windraw.c が dirty にする。 */
static int g_touch_y0 = 0x7fffffff, g_touch_y1 = 0;

static inline void touch_rows(int y0, int y1)
{
    if (y0 < g_touch_y0) g_touch_y0 = y0;
    if (y1 > g_touch_y1) g_touch_y1 = y1;
}

int Native3D_TakeTouchedRows(int *y0, int *y1)
{
    int any = g_touch_y1 > g_touch_y0;
    if (y0) *y0 = g_touch_y0;
    if (y1) *y1 = g_touch_y1;
    g_touch_y0 = 0x7fffffff;
    g_touch_y1 = 0;
    return any;
}

/* Z バッファ。深度キーは「大きいほど手前」なので、クリアは 0。
 * ScrBuf と同じ 800x600 を上限に固定確保し、行の刻みも 800 に固定する
 * (フレームバッファの pitch と同じ理由で、可変にすると行がずれる)。 */
#define ZBUF_W 800
#define ZBUF_H 600
static uint32_t g_zbuf[ZBUF_W * ZBUF_H];   /* 24bit の深度キーを 32bit 幅で */
static int      g_z_enable = 1;

void Native3D_SetZEnable(int on)
{
    g_z_enable = on ? 1 : 0;
}

static inline uint16_t *row_ptr(int y)
{
    return (uint16_t *)((uint8_t *)g_fb.buffer + (size_t)y * (size_t)g_fb.pitch);
}

/* RGB565 の合成。nspr の blend_color_mode と同じ流儀に揃えてある。 */
static inline uint16_t n3d_blend(uint16_t src, uint16_t dst, int alpha, int add)
{
    int sr, sg, sb, dr, dg, db, r, g, b;

    if (!add && alpha >= 255)
        return src;
    if (alpha <= 0)
        return dst;

    sr = (src >> 11) & 0x1f; sg = (src >> 5) & 0x3f; sb = src & 0x1f;
    dr = (dst >> 11) & 0x1f; dg = (dst >> 5) & 0x3f; db = dst & 0x1f;

    if (add) {
        r = dr + sr * alpha / 255;
        g = dg + sg * alpha / 255;
        b = db + sb * alpha / 255;
        if (r > 31) r = 31;
        if (g > 63) g = 63;
        if (b > 31) b = 31;
    } else {
        r = (sr * alpha + dr * (255 - alpha)) / 255;
        g = (sg * alpha + dg * (255 - alpha)) / 255;
        b = (sb * alpha + db * (255 - alpha)) / 255;
    }
    return (uint16_t)((r << 11) | (g << 5) | b);
}

void Native3D_Init(void)
{
    /* フレームバッファの結びつけは windraw.c が持っているので、ここでは
     * 触らない。BG_Init（→ Native3DIO_Init → ここ）が WinDraw_Init より
     * 後に走ると、描画先を失ったまま解像度が変わるまで復帰しない。 */
    g_vp_x0 = g_vp_y0 = g_vp_x1 = g_vp_y1 = 0;
    g_poly_count = 0;
    g_pixel_count = 0;
    Native3D_ResetGeometry();
    if (g_fb.buffer)
        Native3D_SetViewport(0, 0, g_fb.width, g_fb.height);
}

void Native3D_Cleanup(void)
{
    int i;
    for (i = 0; i < N3D_MAX_MODELS; i++)
        Native3D_ModelFree(i);
    g_fb.buffer = NULL;
}

void Native3D_SetFrameBuffer(const FrameBuffer *fb)
{
    if (!fb)
        return;
    g_fb = *fb;
    /* 描画矩形が未設定、または新しいバッファからはみ出す場合は全面にする */
    if (g_vp_x1 <= g_vp_x0 || g_vp_y1 <= g_vp_y0 ||
        g_vp_x1 > fb->width || g_vp_y1 > fb->height)
        Native3D_SetViewport(0, 0, fb->width, fb->height);
}

void Native3D_SetViewport(int x, int y, int w, int h)
{
    int x1 = x + w;
    int y1 = y + h;

    if (x < 0) x = 0;
    if (y < 0) y = 0;
    if (x1 > g_fb.width)  x1 = g_fb.width;
    if (y1 > g_fb.height) y1 = g_fb.height;

    g_vp_x0 = x;
    g_vp_y0 = y;
    g_vp_x1 = (x1 > x) ? x1 : x;
    g_vp_y1 = (y1 > y) ? y1 : y;
}

void Native3D_ClearZ(void)
{
    int y, w;

    if (g_vp_x0 >= ZBUF_W)
        return;
    w = g_vp_x1 - g_vp_x0;
    if (g_vp_x0 + w > ZBUF_W)
        w = ZBUF_W - g_vp_x0;
    if (w <= 0)
        return;
    for (y = g_vp_y0; y < g_vp_y1 && y < ZBUF_H; y++)
        memset(&g_zbuf[y * ZBUF_W + g_vp_x0], 0, (size_t)w * sizeof(g_zbuf[0]));
}

void Native3D_Clear(uint16_t color)
{
    int y, x;

    if (!g_fb.buffer)
        return;

    if (g_vp_x1 > g_vp_x0)
        touch_rows(g_vp_y0, g_vp_y1);
    for (y = g_vp_y0; y < g_vp_y1; y++) {
        uint16_t *p = row_ptr(y) + g_vp_x0;
        for (x = g_vp_x0; x < g_vp_x1; x++)
            *p++ = color;
    }
    if (g_z_enable)
        Native3D_ClearZ();
}

/* 16.16 固定小数点の切り捨て / 切り上げ (負数でも正しく丸める) */
static inline int64_t fx_floor64(int64_t v)
{
    return (v >= 0) ? (v >> 16) : -((-v + 0xffff) >> 16);
}
static inline int64_t fx_ceil64(int64_t v) { return -fx_floor64(-v); }

static inline int32_t sat_screen(int64_t v)
{
    if (v < -N3D_SCREEN_LIMIT) return -N3D_SCREEN_LIMIT;
    if (v >  N3D_SCREEN_LIMIT) return  N3D_SCREEN_LIMIT;
    return (int32_t)v;
}

static inline uint32_t sat_key(uint32_t z)
{
    return (z > N3D_ZMAX) ? N3D_ZMAX : z;
}

/*
 * 1 スキャンラインを塗る。
 *   xl_fx / xr_fx: 画素中心の高さ (y + 0.5) での左右の辺の x (16.16)
 *   izl / izr    : 同じ位置での深度キー (24bit)
 * 塗るのは画素中心 (x + 0.5) が半開区間 [xl, xr) に入る画素。隣り合う多角形の
 * 共有辺上の画素はちょうど片方だけが塗るので、半透明・加算で二重に合成されない。
 * 1/z は画面空間で線形なので、画素中心での深度を直線補間する。
 *
 * 値域 (|x| <= 2^20 画素、深度 < 2^24) のもとで、すべての中間値は int64 に収まる:
 *   dx_fx <= 2^37, diz * off_fx <= 2^61, diz << 32 <= 2^56。
 */
static void fill_span(int y, int64_t xl_fx, int64_t xr_fx, uint32_t izl, uint32_t izr,
                      uint16_t color, int alpha, int add, uint8_t flags)
{
    uint16_t *p;
    uint32_t *z;
    int ztest, zwrite, n;
    int64_t x0, x1, dx_fx, diz, off_fx, num, iz_fx, diz_fx;

    dx_fx = xr_fx - xl_fx;
    if (dx_fx <= 0)
        return;

    /* 画素中心 x + 0.5 >= xl となる最小の x、x + 0.5 >= xr となる最小の x */
    x0 = fx_ceil64(xl_fx - 0x8000);
    x1 = fx_ceil64(xr_fx - 0x8000);
    if (x0 < g_vp_x0) x0 = g_vp_x0;
    if (x1 > g_vp_x1) x1 = g_vp_x1;
    if (x0 >= x1)
        return;

    /* 先頭画素の中心での深度 (24.16) と 1 画素あたりの増分 */
    diz    = (int64_t)izr - (int64_t)izl;
    off_fx = (x0 << 16) + 0x8000 - xl_fx;          /* 0 <= off_fx < dx_fx */
    num    = diz * off_fx;
    iz_fx  = ((int64_t)izl << 16) + (num / dx_fx) * 65536
           + ((num % dx_fx) * 65536) / dx_fx;
    diz_fx = (diz * ((int64_t)1 << 32)) / dx_fx;

    ztest  = g_z_enable && !(flags & N3D_PF_NOZTEST) && y < ZBUF_H;
    zwrite = ztest && !(flags & N3D_PF_NOZWRITE);

    touch_rows(y, y + 1);
    p = row_ptr(y) + x0;
    z = &g_zbuf[y * ZBUF_W + x0];
    n = (int)(x1 - x0);
    g_pixel_count += (uint32_t)n;

    if (!ztest) {
        if (!add && alpha >= 255) {
            while (n--)
                *p++ = color;
        } else {
            while (n--) {
                *p = n3d_blend(color, *p, alpha, add);
                p++;
            }
        }
        return;
    }

    while (n--) {
        int64_t  v  = iz_fx >> 16;
        uint32_t iz = (v < 0) ? 0u : (v > (int64_t)N3D_ZMAX) ? N3D_ZMAX : (uint32_t)v;
        if (iz > *z) {
            *p = (!add && alpha >= 255) ? color : n3d_blend(color, *p, alpha, add);
            if (zwrite)
                *z = iz;
        }
        p++;
        z++;
        iz_fx += diz_fx;
    }
}

void Native3D_DrawLine(int x0, int y0, int x1, int y1,
                       uint16_t color, uint8_t alpha, uint8_t flags)
{
    int dx, dy, sx, sy, err, e2;
    int add = (flags & N3D_PF_ADD) != 0;

    if (!g_fb.buffer)
        return;

    /* Debug edges may project far beyond the viewport near the camera.
     * Clip before Bresenham so cost is bounded by screen size, not by the
     * projected coordinates. Liang-Barsky also avoids integer overflow. */
    {
        double ax = x0, ay = y0, vx = (double)x1 - x0, vy = (double)y1 - y0;
        double pp[4] = {-vx, vx, -vy, vy};
        double qq[4] = {ax - g_vp_x0, g_vp_x1 - 1 - ax,
                        ay - g_vp_y0, g_vp_y1 - 1 - ay};
        double t0 = 0, t1 = 1;
        int k;
        if (g_vp_x1 <= g_vp_x0 || g_vp_y1 <= g_vp_y0) return;
        for (k = 0; k < 4; k++) {
            if (pp[k] == 0) { if (qq[k] < 0) return; }
            else {
                double t = qq[k] / pp[k];
                if (pp[k] < 0) { if (t > t0) t0 = t; }
                else if (t < t1) t1 = t;
                if (t0 > t1) return;
            }
        }
        x0 = (int)(ax + t0 * vx); y0 = (int)(ay + t0 * vy);
        x1 = (int)(ax + t1 * vx); y1 = (int)(ay + t1 * vy);
    }
    touch_rows(y0 < y1 ? y0 : y1, (y0 < y1 ? y1 : y0) + 1);

    dx = abs(x1 - x0);
    dy = -abs(y1 - y0);
    sx = (x0 < x1) ? 1 : -1;
    sy = (y0 < y1) ? 1 : -1;
    err = dx + dy;

    for (;;) {
        if (x0 >= g_vp_x0 && x0 < g_vp_x1 && y0 >= g_vp_y0 && y0 < g_vp_y1) {
            uint16_t *p = row_ptr(y0) + x0;
            *p = n3d_blend(color, *p, alpha, add);
            g_pixel_count++;
        }
        if (x0 == x1 && y0 == y1)
            break;
        e2 = err * 2;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
    }
}

void Native3D_DrawPoly(const N3DPoly *p)
{
    int i, y, ymin, ymax;
    int add, alpha;
    int32_t  vx[N3D_MAX_POLY_VERTS], vy[N3D_MAX_POLY_VERTS];
    uint32_t vz[N3D_MAX_POLY_VERTS];

    if (!g_fb.buffer || !p || p->nv < 2 || p->nv > N3D_MAX_POLY_VERTS)
        return;

    add   = (p->flags & N3D_PF_ADD) != 0;
    alpha = p->alpha;
    if (alpha <= 0)
        return;

    if (p->flags & N3D_PF_WIRE) {
        for (i = 0; i < p->nv; i++) {
            const N3DVertex *a = &p->v[i];
            const N3DVertex *b = &p->v[(i + 1) % p->nv];
            Native3D_DrawLine((int)a->x, (int)a->y, (int)b->x, (int)b->y,
                              p->color, (uint8_t)alpha, p->flags);
        }
        g_poly_count++;
        return;
    }

    if (p->nv < 3)
        return;

    /* 頂点を飽和範囲に収める (呼び出し元が範囲外を渡しても演算があふれない) */
    for (i = 0; i < p->nv; i++) {
        vx[i] = sat_screen(p->v[i].x);
        vy[i] = sat_screen(p->v[i].y);
        vz[i] = sat_key(p->v[i].z);
    }

    ymin = ymax = vy[0];
    for (i = 1; i < p->nv; i++) {
        if (vy[i] < ymin) ymin = vy[i];
        if (vy[i] > ymax) ymax = vy[i];
    }
    if (ymin < g_vp_y0) ymin = g_vp_y0;
    if (ymax > g_vp_y1) ymax = g_vp_y1;
    if (ymin >= ymax)
        return;

    /* 塗りの規則: 画素中心 (x + 0.5, y + 0.5) が多角形の内側 (左・上の辺を含み、
     * 右・下の辺を含まない) にある画素を塗る。頂点は整数座標なので、行 y は
     * 頂点 Y の半開区間 [ymin, ymax) になる。 */
    for (y = ymin; y < ymax; y++) {
        int64_t  xl = INT64_MAX, xr = INT64_MIN;
        uint32_t izl = 0, izr = 0;

        /* 各辺との交点。y は半開区間 [min,max) で判定するので、
         * 共有頂点で 2 回数えることがなく、凸なら必ず交点はちょうど 2 個。 */
        for (i = 0; i < p->nv; i++) {
            int j = (i + 1) % p->nv;
            int ta, tb;
            int64_t num2, den2, x;
            uint32_t iz;

            if (vy[i] == vy[j])
                continue;
            /* 辺は常に上の頂点から下の頂点へ向けて計算する。隣の多角形が同じ辺を
             * 逆向きに持っていても、交点がビット単位で一致する。 */
            if (vy[i] < vy[j]) { ta = i; tb = j; } else { ta = j; tb = i; }
            if (y < vy[ta] || y >= vy[tb])
                continue;

            /* t = (y + 0.5 - ya) / (yb - ya) = num2 / den2 */
            num2 = 2 * ((int64_t)y - vy[ta]) + 1;
            den2 = 2 * ((int64_t)vy[tb] - vy[ta]);
            x  = ((int64_t)vx[ta] << 16)
               + (((int64_t)vx[tb] - vx[ta]) * num2 * 65536) / den2;
            iz = (uint32_t)((int64_t)vz[ta]
               + (((int64_t)vz[tb] - (int64_t)vz[ta]) * num2) / den2);
            if (x < xl) { xl = x; izl = iz; }
            if (x > xr) { xr = x; izr = iz; }
        }

        if (xl == INT64_MAX)
            continue;
        fill_span(y, xl, xr, izl, izr, p->color, alpha, add, p->flags);
    }

    g_poly_count++;
}

uint32_t Native3D_GetPolyCount(void)  { return g_poly_count; }
uint32_t Native3D_GetPixelCount(void) { return g_pixel_count; }

void Native3D_ResetCounters(void)
{
    g_poly_count = 0;
    g_pixel_count = 0;
}

/* ====================================================================== *
 * P2: 行列ユニットとモデル
 *
 * 固定小数点の約束:
 *   - 行列の回転部 m[0..2],[4..6],[8..10] は Q16.16 (1.0 = 65536)
 *   - 行列の平行移動 m[3],m[7],m[11] は Q16.16 のワールド単位
 *   - モデル頂点は int16 の整数（モデル単位）
 *   したがって「Q16.16 × 整数 = Q16.16」がそのまま成り立ち、
 *   変換は cam = m0*vx + m1*vy + m2*vz + m3 で済む。
 * ====================================================================== */

#include <math.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846   /* MSVC defines it only with _USE_MATH_DEFINES */
#endif

#define FX_SHIFT 16
#define FX_ONE   (1 << FX_SHIFT)

/* 角度は 0-65535 で 1 周。sin/cos は Q16.16。 */
#define N3D_SIN_BITS  12
#define N3D_SIN_SIZE  (1 << N3D_SIN_BITS)          /* 4096 */
static int32_t g_sin[N3D_SIN_SIZE];
static int     g_sin_ready;

static void sin_init(void)
{
    int i;
    if (g_sin_ready)
        return;
    for (i = 0; i < N3D_SIN_SIZE; i++)
        g_sin[i] = (int32_t)(sin(2.0 * M_PI * i / N3D_SIN_SIZE) * (double)FX_ONE);
    g_sin_ready = 1;
}

static inline int32_t fx_sin(uint16_t a)
{
    return g_sin[(a >> (16 - N3D_SIN_BITS)) & (N3D_SIN_SIZE - 1)];
}

static inline int32_t fx_cos(uint16_t a)
{
    return fx_sin((uint16_t)(a + 0x4000));
}

static inline int32_t fx_mul(int32_t a, int32_t b)
{
    return (int32_t)(((int64_t)a * (int64_t)b) >> FX_SHIFT);
}

/* --- 行列レジスタファイル --------------------------------------------- */

static N3DMat g_mat[N3D_MAT_SLOTS];
static int    g_view_slot;
static int    g_proj_cx, g_proj_cy;
static uint16_t g_proj_dist = 256;      /* Q8.8 = 1.0 画素。ゲストが設定する */
static int32_t  g_proj_near = FX_ONE;   /* Q16.16 */

static inline int mat_ok(int i) { return i >= 0 && i < N3D_MAT_SLOTS; }

void Native3D_MatIdent(int dst)
{
    N3DMat *d;
    if (!mat_ok(dst))
        return;
    d = &g_mat[dst];
    memset(d, 0, sizeof(*d));
    d->m[0] = d->m[5] = d->m[10] = FX_ONE;
}

void Native3D_MatLoad(int dst, const N3DMat *src)
{
    if (mat_ok(dst) && src)
        g_mat[dst] = *src;
}

void Native3D_MatStore(int src, N3DMat *out)
{
    if (mat_ok(src) && out)
        *out = g_mat[src];
}

/* dst = dst ∘ src。src を先に適用してから dst を適用する合成。 */
void Native3D_MatMul(int dst, int src)
{
    N3DMat r;
    const int32_t *a, *b;
    int i;

    if (!mat_ok(dst) || !mat_ok(src))
        return;

    a = g_mat[dst].m;
    b = g_mat[src].m;

    for (i = 0; i < 3; i++) {
        const int32_t a0 = a[i * 4 + 0], a1 = a[i * 4 + 1], a2 = a[i * 4 + 2];
        r.m[i * 4 + 0] = fx_mul(a0, b[0]) + fx_mul(a1, b[4]) + fx_mul(a2, b[8]);
        r.m[i * 4 + 1] = fx_mul(a0, b[1]) + fx_mul(a1, b[5]) + fx_mul(a2, b[9]);
        r.m[i * 4 + 2] = fx_mul(a0, b[2]) + fx_mul(a1, b[6]) + fx_mul(a2, b[10]);
        r.m[i * 4 + 3] = fx_mul(a0, b[3]) + fx_mul(a1, b[7]) + fx_mul(a2, b[11])
                       + a[i * 4 + 3];
    }
    g_mat[dst] = r;
}

void Native3D_MakeTRS(N3DMat *d, uint16_t rx, uint16_t ry, uint16_t rz,
                      int32_t tx, int32_t ty, int32_t tz, uint16_t scale_q8)
{
    int32_t sx, cx, sy, cy, sz, cz, s;

    if (!d)
        return;

    sin_init();
    sx = fx_sin(rx); cx = fx_cos(rx);
    sy = fx_sin(ry); cy = fx_cos(ry);
    sz = fx_sin(rz); cz = fx_cos(rz);
    s  = ((int32_t)(scale_q8 ? scale_q8 : 256)) << 8;   /* Q8.8 -> Q16.16 */

    /* R = Rz * Ry * Rx（Web 版と同じ順序: X→Y→Z の順に適用） */
    d->m[0] = fx_mul(cz, cy);
    d->m[1] = fx_mul(fx_mul(cz, sy), sx) - fx_mul(sz, cx);
    d->m[2] = fx_mul(fx_mul(cz, sy), cx) + fx_mul(sz, sx);
    d->m[3] = tx;

    d->m[4] = fx_mul(sz, cy);
    d->m[5] = fx_mul(fx_mul(sz, sy), sx) + fx_mul(cz, cx);
    d->m[6] = fx_mul(fx_mul(sz, sy), cx) - fx_mul(cz, sx);
    d->m[7] = ty;

    d->m[8]  = -sy;
    d->m[9]  = fx_mul(cy, sx);
    d->m[10] = fx_mul(cy, cx);
    d->m[11] = tz;

    if (s != FX_ONE) {
        int i, j;
        for (i = 0; i < 3; i++)
            for (j = 0; j < 3; j++)
                d->m[i * 4 + j] = fx_mul(d->m[i * 4 + j], s);
    }
}

void Native3D_MatTRS(int dst, uint16_t rx, uint16_t ry, uint16_t rz,
                     int32_t tx, int32_t ty, int32_t tz, uint16_t scale_q8)
{
    if (mat_ok(dst))
        Native3D_MakeTRS(&g_mat[dst], rx, ry, rz, tx, ty, tz, scale_q8);
}

static void vec_norm(double *v)
{
    double l = sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
    if (l < 1e-9)
        l = 1.0;
    v[0] /= l; v[1] /= l; v[2] /= l;
}

void Native3D_MatLookAt(int dst, const int32_t *eye_at_up)
{
    double eye[3], at[3], up[3], f[3], r[3], u[3];
    N3DMat *d;
    int i;

    if (!mat_ok(dst) || !eye_at_up)
        return;

    for (i = 0; i < 3; i++) {
        eye[i] = (double)eye_at_up[i]     / FX_ONE;
        at[i]  = (double)eye_at_up[3 + i] / FX_ONE;
        up[i]  = (double)eye_at_up[6 + i] / FX_ONE;
    }

    /* 前方向（カメラは +Z を見る右手系ではなく、画面奥を +Z とする） */
    for (i = 0; i < 3; i++)
        f[i] = at[i] - eye[i];
    vec_norm(f);

    /* r = up × f, u = f × r */
    r[0] = up[1] * f[2] - up[2] * f[1];
    r[1] = up[2] * f[0] - up[0] * f[2];
    r[2] = up[0] * f[1] - up[1] * f[0];
    vec_norm(r);

    u[0] = f[1] * r[2] - f[2] * r[1];
    u[1] = f[2] * r[0] - f[0] * r[2];
    u[2] = f[0] * r[1] - f[1] * r[0];

    d = &g_mat[dst];
    d->m[0] = (int32_t)(r[0] * FX_ONE);
    d->m[1] = (int32_t)(r[1] * FX_ONE);
    d->m[2] = (int32_t)(r[2] * FX_ONE);
    d->m[3] = (int32_t)(-(r[0] * eye[0] + r[1] * eye[1] + r[2] * eye[2]) * FX_ONE);

    d->m[4] = (int32_t)(u[0] * FX_ONE);
    d->m[5] = (int32_t)(u[1] * FX_ONE);
    d->m[6] = (int32_t)(u[2] * FX_ONE);
    d->m[7] = (int32_t)(-(u[0] * eye[0] + u[1] * eye[1] + u[2] * eye[2]) * FX_ONE);

    d->m[8]  = (int32_t)(f[0] * FX_ONE);
    d->m[9]  = (int32_t)(f[1] * FX_ONE);
    d->m[10] = (int32_t)(f[2] * FX_ONE);
    d->m[11] = (int32_t)(-(f[0] * eye[0] + f[1] * eye[1] + f[2] * eye[2]) * FX_ONE);
}

void Native3D_SetViewMatrix(int slot)
{
    if (mat_ok(slot))
        g_view_slot = slot;
}

void Native3D_SetProjection(int cx, int cy, uint16_t dist_q8, int32_t near_q16)
{
    g_proj_cx = cx;
    g_proj_cy = cy;
    g_proj_dist = dist_q8 ? dist_q8 : 256;
    g_proj_near = (near_q16 > 0) ? near_q16 : 1;
}

/* --- モデル ------------------------------------------------------------ */

typedef struct {
    N3DModelVert *verts;
    N3DFace      *faces;
    int           nverts, nfaces;
    int16_t       radius;
    uint16_t      flags;
} N3DModelSlot;

static N3DModelSlot g_models[N3D_MAX_MODELS];

static inline int model_ok(int id) { return id >= 0 && id < N3D_MAX_MODELS; }

int Native3D_ModelExists(int id)
{
    return model_ok(id) && g_models[id].verts && g_models[id].faces;
}

void Native3D_ModelFree(int id)
{
    if (!model_ok(id))
        return;
    free(g_models[id].verts);
    free(g_models[id].faces);
    memset(&g_models[id], 0, sizeof(g_models[id]));
}

int Native3D_ModelSet(int id, int nverts, int nfaces,
                      const N3DModelVert *verts, const N3DFace *faces,
                      int16_t radius, uint16_t flags)
{
    N3DModelSlot *s;
    int i, j;

    if (!model_ok(id) || nverts <= 0 || nfaces <= 0 || !verts || !faces)
        return 0;
    /* 上限を超えるモデルは描画時に黙って捨てられ、セーブステートにも入らない
     * ので、取り込み時に拒否する。 */
    if (nverts > N3D_MAX_MODEL_VERTS || nfaces > N3D_MAX_MODEL_FACES)
        return 0;

    /* 面が指す頂点番号が範囲内かを取り込み時に確かめる。
     * ここを通さないと、壊れたモデルが毎フレーム範囲外読みになる。 */
    for (i = 0; i < nfaces; i++) {
        if (faces[i].nv < 3 || faces[i].nv > 4)
            return 0;
        for (j = 0; j < faces[i].nv; j++)
            if (faces[i].idx[j] >= (uint16_t)nverts)
                return 0;
    }

    Native3D_ModelFree(id);
    s = &g_models[id];
    s->verts = (N3DModelVert *)malloc(sizeof(N3DModelVert) * (size_t)nverts);
    s->faces = (N3DFace *)malloc(sizeof(N3DFace) * (size_t)nfaces);
    if (!s->verts || !s->faces) {
        Native3D_ModelFree(id);
        return 0;
    }
    memcpy(s->verts, verts, sizeof(N3DModelVert) * (size_t)nverts);
    memcpy(s->faces, faces, sizeof(N3DFace) * (size_t)nfaces);
    s->nverts = nverts;
    s->nfaces = nfaces;
    s->radius = radius;
    s->flags  = flags;
    return 1;
}

/* --- 変換と投影 --------------------------------------------------------- */

typedef struct {
    int32_t cx, cy, cz;  /* カメラ空間 (Q16.16) */
    int32_t sx, sy;      /* 画面座標 (整数) */
    uint32_t iz;         /* 深度キー 0..N3D_ZMAX (大きいほど手前) */
    int     visible;     /* ニア平面より奥にある */
} XVert;

static XVert g_xv[N3D_MAX_MODEL_VERTS];

/* ライティングとフォグ */
static double  g_light[3] = { 0.0, 0.0, -1.0 };
static int     g_ambient  = 80;
static uint16_t g_fog_color;
static int32_t g_fog_near, g_fog_far;   /* far <= near で無効 */

void Native3D_SetLight(int16_t x, int16_t y, int16_t z, uint8_t ambient)
{
    double v[3];
    v[0] = (double)x / 16384.0;
    v[1] = (double)y / 16384.0;
    v[2] = (double)z / 16384.0;
    if (v[0] == 0.0 && v[1] == 0.0 && v[2] == 0.0)
        v[2] = -1.0;
    vec_norm(v);
    g_light[0] = v[0];
    g_light[1] = v[1];
    g_light[2] = v[2];
    g_ambient = ambient;
}

void Native3D_SetFog(uint16_t color, int32_t near_q16, int32_t far_q16)
{
    g_fog_color = color;
    g_fog_near = near_q16;
    g_fog_far  = far_q16;
}

static inline int32_t xform_axis(const int32_t *r, int vx, int vy, int vz)
{
    int64_t v = (int64_t)r[0] * vx + (int64_t)r[1] * vy + (int64_t)r[2] * vz;
    v += r[3];
    if (v >  (int64_t)INT32_MAX) v =  INT32_MAX;
    if (v < -(int64_t)INT32_MAX) v = -INT32_MAX;
    return (int32_t)v;
}

/* 24bit の深度キー。N3D_ZMAX (2^24-1) * near < 2^55 なので int64 に収まる。 */
static inline uint32_t depth_key(int32_t cz)
{
    int64_t k;
    if (cz <= g_proj_near)
        return N3D_ZMAX;
    k = ((int64_t)N3D_ZMAX * g_proj_near) / cz;
    if (k < 1) k = 1;
    return (uint32_t)k;
}

/* 投影。結果は ±N3D_SCREEN_LIMIT で飽和させる。int32 へそのまま切り詰めると、
 * NEAR を極端に小さくしたときに値が巻き戻り、画面全体を覆う多角形になる。 */
static inline void project(int32_t cx, int32_t cy, int32_t cz,
                           int32_t *sx, int32_t *sy)
{
    *sx = sat_screen((int64_t)g_proj_cx + ((int64_t)cx * g_proj_dist) / ((int64_t)cz * 256));
    *sy = sat_screen((int64_t)g_proj_cy + ((int64_t)cy * g_proj_dist) / ((int64_t)cz * 256));
}

/* RGB565 に明るさ（0-255 の係数）を掛ける */
static inline uint16_t shade_color(uint16_t c, int lum)
{
    int r = ((c >> 11) & 0x1f) * lum / 255;
    int g = ((c >> 5)  & 0x3f) * lum / 255;
    int b = ( c        & 0x1f) * lum / 255;
    return (uint16_t)((r << 11) | (g << 5) | b);
}

/* 色をフォグ色へ f/255 だけ寄せる */
static inline uint16_t fog_color(uint16_t c, int f)
{
    int r = (((c >> 11) & 0x1f) * (255 - f) + ((g_fog_color >> 11) & 0x1f) * f) / 255;
    int g = (((c >> 5)  & 0x3f) * (255 - f) + ((g_fog_color >> 5)  & 0x3f) * f) / 255;
    int b = (( c        & 0x1f) * (255 - f) + ( g_fog_color        & 0x1f) * f) / 255;
    return (uint16_t)((r << 11) | (g << 5) | b);
}

/* ニア平面 (cz >= near) で凸多角形を切る。カメラ空間のまま処理する。
 * 出力頂点数は入力 +1 までしか増えない（切る平面が 1 枚なので）。 */
typedef struct { int32_t x, y, z; } CVert;

static int clip_near(const CVert *in, int n, CVert *out)
{
    int i, m = 0;

    for (i = 0; i < n; i++) {
        const CVert *a = &in[i];
        const CVert *b = &in[(i + 1) % n];
        int ain = a->z >= g_proj_near;
        int bin = b->z >= g_proj_near;

        if (ain)
            out[m++] = *a;
        if (ain != bin) {
            /* a-b が平面と交わる点。t = (near - az) / (bz - az) */
            int64_t dz = (int64_t)b->z - a->z;
            int64_t t;
            if (dz == 0)
                continue;
            t = (((int64_t)g_proj_near - a->z) << 16) / dz;   /* Q16 */
            /* 差は int64 で取る (int32 のまま引くと ±2^31 付近であふれる) */
            out[m].x = (int32_t)((int64_t)a->x + ((((int64_t)b->x - a->x) * t) >> 16));
            out[m].y = (int32_t)((int64_t)a->y + ((((int64_t)b->y - a->y) * t) >> 16));
            out[m].z = g_proj_near;
            m++;
        }
        if (m >= N3D_MAX_POLY_VERTS)
            break;
    }
    return m;
}

/* Debug bounds are the model-space AABB transformed with the instance.
 * Clip each edge at the near plane before projection; never join points
 * behind the camera through the screen. */
int Native3D_BuildBoundsPolys(int id, const N3DMat *mm, N3DPoly *out, int cap)
{
    int lo[3], hi[3], i, j, axis, n = 0;
    CVert corners[8];
    const N3DModelSlot *s;
    const int32_t *view = g_mat[g_view_slot].m;
    if (!Native3D_ModelExists(id) || !mm || !out || cap <= 0) return 0;
    s = &g_models[id];
    lo[0] = hi[0] = s->verts[0].x;
    lo[1] = hi[1] = s->verts[0].y;
    lo[2] = hi[2] = s->verts[0].z;
    for (i = 1; i < s->nverts; i++) {
        int v[3] = {s->verts[i].x, s->verts[i].y, s->verts[i].z};
        for (j = 0; j < 3; j++) {
            if (v[j] < lo[j]) lo[j] = v[j];
            if (v[j] > hi[j]) hi[j] = v[j];
        }
    }
    for (i = 0; i < 8; i++) {
        int x = i & 1 ? hi[0] : lo[0], y = i & 2 ? hi[1] : lo[1];
        int z = i & 4 ? hi[2] : lo[2];
        int32_t wx = xform_axis(mm->m, x, y, z);
        int32_t wy = xform_axis(mm->m + 4, x, y, z);
        int32_t wz = xform_axis(mm->m + 8, x, y, z);
        corners[i].x = fx_mul(view[0], wx) + fx_mul(view[1], wy) + fx_mul(view[2], wz) + view[3];
        corners[i].y = fx_mul(view[4], wx) + fx_mul(view[5], wy) + fx_mul(view[6], wz) + view[7];
        corners[i].z = fx_mul(view[8], wx) + fx_mul(view[9], wy) + fx_mul(view[10], wz) + view[11];
    }
    for (i = 0; i < 8; i++) for (axis = 1; axis <= 4; axis <<= 1) {
        CVert a = corners[i], b = corners[i | axis];
        N3DPoly *p;
        if ((i & axis) || n >= cap) continue;
        if (a.z < g_proj_near && b.z < g_proj_near) continue;
        if (a.z < g_proj_near || b.z < g_proj_near) {
            CVert *near = a.z < g_proj_near ? &a : &b;
            CVert *far = a.z < g_proj_near ? &b : &a;
            double t = ((double)g_proj_near - near->z) / ((double)far->z - near->z);
            near->x += (int32_t)(((double)far->x - near->x) * t);
            near->y += (int32_t)(((double)far->y - near->y) * t);
            near->z = g_proj_near;
        }
        p = &out[n++];
        memset(p, 0, sizeof(*p));
        p->nv = 2; p->color = 0x07ff; p->alpha = 255;
        p->flags = N3D_PF_WIRE | N3D_PF_NOZTEST | N3D_PF_NOZWRITE;
        project(a.x, a.y, a.z, &p->v[0].x, &p->v[0].y);
        project(b.x, b.y, b.z, &p->v[1].x, &p->v[1].y);
    }
    return n;
}

int Native3D_BuildModelPolys(int model_id, const N3DMat *model_mat,
                             uint16_t color_mod, uint8_t alpha, uint8_t flags,
                             N3DPoly *out, int out_max)
{
    N3DMat mv;
    const N3DModelSlot *s;
    int i, k, n = 0;

    if (!Native3D_ModelExists(model_id) || !model_mat || !out || out_max <= 0)
        return 0;

    s = &g_models[model_id];
    if (s->nverts > N3D_MAX_MODEL_VERTS)
        return 0;

    /* modelview = view ∘ model。行列レジスタを汚さずにその場で作る。 */
    {
        const int32_t *a = g_mat[g_view_slot].m;
        const int32_t *b = model_mat->m;
        for (i = 0; i < 3; i++) {
            const int32_t a0 = a[i * 4 + 0], a1 = a[i * 4 + 1], a2 = a[i * 4 + 2];
            mv.m[i * 4 + 0] = fx_mul(a0, b[0]) + fx_mul(a1, b[4]) + fx_mul(a2, b[8]);
            mv.m[i * 4 + 1] = fx_mul(a0, b[1]) + fx_mul(a1, b[5]) + fx_mul(a2, b[9]);
            mv.m[i * 4 + 2] = fx_mul(a0, b[2]) + fx_mul(a1, b[6]) + fx_mul(a2, b[10]);
            mv.m[i * 4 + 3] = fx_mul(a0, b[3]) + fx_mul(a1, b[7]) + fx_mul(a2, b[11])
                            + a[i * 4 + 3];
        }
    }

    /* 頂点変換。ニアより奥のものだけ投影も済ませておく。 */
    for (i = 0; i < s->nverts; i++) {
        const N3DModelVert *v = &s->verts[i];
        XVert *x = &g_xv[i];

        x->cx = xform_axis(&mv.m[0], v->x, v->y, v->z);
        x->cy = xform_axis(&mv.m[4], v->x, v->y, v->z);
        x->cz = xform_axis(&mv.m[8], v->x, v->y, v->z);

        if (x->cz < g_proj_near) {
            x->visible = 0;
            x->sx = x->sy = 0;
            x->iz = 0;
            continue;
        }
        x->visible = 1;
        project(x->cx, x->cy, x->cz, &x->sx, &x->sy);
        x->iz = depth_key(x->cz);
    }

    for (i = 0; i < s->nfaces && n < out_max; i++) {
        const N3DFace *f = &s->faces[i];
        N3DPoly *p;
        CVert    cv[N3D_MAX_POLY_VERTS];
        int      nv = 0, nvis = 0;
        int64_t  area2;
        int32_t  zsum = 0;
        uint16_t col;
        int      lum;

        for (k = 0; k < f->nv; k++)
            if (g_xv[f->idx[k]].visible)
                nvis++;

        if (nvis == 0)
            continue;

        if (nvis == f->nv) {
            /* 全頂点が奥。投影済みの値をそのまま使う。 */
            nv = f->nv;
            for (k = 0; k < nv; k++) {
                const XVert *x = &g_xv[f->idx[k]];
                cv[k].x = x->cx;
                cv[k].y = x->cy;
                cv[k].z = x->cz;
            }
        } else {
            /* ニア平面をまたぐ面だけ切る。 */
            CVert src[N3D_MAX_POLY_VERTS];
            for (k = 0; k < f->nv; k++) {
                const XVert *x = &g_xv[f->idx[k]];
                src[k].x = x->cx;
                src[k].y = x->cy;
                src[k].z = x->cz;
            }
            nv = clip_near(src, f->nv, cv);
            if (nv < 3)
                continue;
        }

        if (nv > N3D_MAX_POLY_VERTS)
            nv = N3D_MAX_POLY_VERTS;

        p = &out[n];
        p->nv = nv;
        for (k = 0; k < nv; k++) {
            project(cv[k].x, cv[k].y, cv[k].z, &p->v[k].x, &p->v[k].y);
            p->v[k].z = depth_key(cv[k].z);
            zsum += cv[k].z >> 8;      /* 平均用。オーバーフロー回避に先に落とす */
        }
        for (k = nv; k < N3D_MAX_POLY_VERTS; k++)
            p->v[k].x = p->v[k].y = p->v[k].z = 0;

        /* 画面座標の符号つき面積でバックフェースカリング。
         * 法線を使わないので、モデルの法線が壊れていても表裏が一貫する。
         * 面積は全頂点から求める (靴ひも公式)。先頭 3 頂点だけで判定すると、
         * その 3 点が一直線に並ぶ四角形や、ニアクリップで生じた頂点を含む
         * 多角形が面積 0 として捨てられてしまう。座標は ±2^20 に飽和済みなので
         * 各項は 2^41 未満。 */
        area2 = 0;
        for (k = 0; k < nv; k++) {
            const N3DVertex *a = &p->v[k];
            const N3DVertex *b = &p->v[(k + 1) % nv];
            area2 += (int64_t)a->x * b->y - (int64_t)b->x * a->y;
        }
        if (area2 == 0)
            continue;
        if (!(flags & N3D_PF_WIRE) && !(s->flags & 0x01) && area2 > 0)   /* bit0 = 両面 */
            continue;

        /* 明るさ: カメラ空間の面法線と平行光源の内積。
         * 法線はモデルの nx/ny/nz ではなく、変換後の頂点から作る。
         * 抽出モデルの法線は表裏が揃っていないことがあり、当てにならない。 */
        if (f->fflags & N3D_FF_EMISSIVE) {
            lum = 255;
        } else {
            /* 法線は全頂点から Newell 法で求める (先頭 3 点が一直線でも求まる)。
             * 差は double で取るので int32 のあふれも起きない。 */
            double nx = 0.0, ny = 0.0, nz = 0.0, nl, d;
            int    kk;
            for (kk = 0; kk < nv; kk++) {
                const CVert *a = &cv[kk];
                const CVert *b = &cv[(kk + 1) % nv];
                nx += ((double)a->y - b->y) * ((double)a->z + b->z);
                ny += ((double)a->z - b->z) * ((double)a->x + b->x);
                nz += ((double)a->x - b->x) * ((double)a->y + b->y);
            }
            nl = sqrt(nx * nx + ny * ny + nz * nz);

            if (nl < 1e-9) {
                lum = g_ambient;
            } else {
                nx /= nl; ny /= nl; nz /= nl;
                /* 見えている側に法線を揃える。カメラ (原点) から面上の点 cv[0] へ
                 * 向かうベクトルと法線の内積が正なら、法線はカメラの反対側を
                 * 向いているので反転する。nz の符号で決めると、透視投影で画面端に
                 * ある表向きの面 (視線が斜めに当たる面) が逆向きと判定され、
                 * カメラを回したときに明暗が反転してちらつく。 */
                if (nx * (double)cv[0].x + ny * (double)cv[0].y +
                    nz * (double)cv[0].z > 0.0) {
                    nx = -nx; ny = -ny; nz = -nz;
                }
                d = -(nx * g_light[0] + ny * g_light[1] + nz * g_light[2]);
                if (d < 0.0) d = 0.0;
                lum = g_ambient + (int)((255 - g_ambient) * d);
                if (lum > 255) lum = 255;
            }
        }

        col = (color_mod == 0xffff) ? f->color : color_mod;
        if (lum != 255)
            col = shade_color(col, lum);

        if (g_fog_far > g_fog_near) {
            int32_t zavg = (nv > 0) ? (zsum / nv) << 8 : 0;
            if (zavg > g_fog_near) {
                int64_t t = ((int64_t)(zavg - g_fog_near) * 255) / (g_fog_far - g_fog_near);
                if (t > 255) t = 255;
                if (t > 0)
                    col = fog_color(col, (int)t);
            }
        }

        p->color = col;
        p->alpha = alpha;
        p->flags = (uint8_t)(flags | ((f->fflags & N3D_FF_ADD)  ? N3D_PF_ADD  : 0)
                                   | ((f->fflags & N3D_FF_WIRE) ? N3D_PF_WIRE : 0));
        if ((p->flags & N3D_PF_ADD) || alpha < 255)
            p->flags |= N3D_PF_NOZWRITE;   /* 半透明は深度を塞がない */

        n++;
    }

    return n;
}

int Native3D_XformPoints(const N3DPointIn *in, N3DPointOut *out, int count)
{
    const int32_t *m = g_mat[g_view_slot].m;
    int i, vis = 0;

    if (!in || !out || count <= 0)
        return 0;

    for (i = 0; i < count; i++) {
        /* 入力は Q16.16 のワールド座標なので、回転部との積は Q16.16 同士。
         * ここだけは整数頂点ではないため >>16 が要る。 */
        int64_t x = ((int64_t)m[0] * in[i].x + (int64_t)m[1] * in[i].y
                   + (int64_t)m[2] * in[i].z) >> 16;
        int64_t y = ((int64_t)m[4] * in[i].x + (int64_t)m[5] * in[i].y
                   + (int64_t)m[6] * in[i].z) >> 16;
        int64_t z = ((int64_t)m[8] * in[i].x + (int64_t)m[9] * in[i].y
                   + (int64_t)m[10] * in[i].z) >> 16;
        int32_t cx, cy, cz, sx, sy;

        x += m[3]; y += m[7]; z += m[11];
        cx = (int32_t)x; cy = (int32_t)y; cz = (int32_t)z;

        if (cz < g_proj_near) {
            out[i].sx = 0;
            out[i].sy = 0;
            out[i].depth = 0;
            continue;
        }
        project(cx, cy, cz, &sx, &sy);
        /* int16 の端まで飽和させてはいけない。呼び出し側が「点の右下」を
         * 出そうとして +1 した瞬間に符号が反転し、画面全体を覆う巨大な
         * ポリゴンになる。余裕をもった範囲で頭打ちにする。 */
        if (sx < -N3D_XFORM_CLAMP) sx = -N3D_XFORM_CLAMP;
        if (sx >  N3D_XFORM_CLAMP) sx =  N3D_XFORM_CLAMP;
        if (sy < -N3D_XFORM_CLAMP) sy = -N3D_XFORM_CLAMP;
        if (sy >  N3D_XFORM_CLAMP) sy =  N3D_XFORM_CLAMP;
        out[i].sx = (int16_t)sx;
        out[i].sy = (int16_t)sy;
        /* ゲストへの出力は 16bit。0 は「不可視」なので見える点は 1 以上にする */
        out[i].depth = N3D_KEY_TO_DEPTH16(depth_key(cz));
        if (out[i].depth == 0)
            out[i].depth = 1;
        vis++;
    }

    return vis;
}

void Native3D_GetGeomState(N3DGeomState *out)
{
    int i;

    if (!out)
        return;
    memset(out, 0, sizeof(*out));

    for (i = 0; i < 12; i++)
        out->view_mat[i] = g_mat[g_view_slot].m[i];
    out->view_slot    = g_view_slot;
    out->proj_cx      = g_proj_cx;
    out->proj_cy      = g_proj_cy;
    out->proj_dist_q8 = g_proj_dist;
    out->proj_near    = g_proj_near;
    out->light_x      = (int)(g_light[0] * 16384.0);
    out->light_y      = (int)(g_light[1] * 16384.0);
    out->light_z      = (int)(g_light[2] * 16384.0);
    out->ambient      = g_ambient;
    out->fog_color    = g_fog_color;
    out->fog_near     = g_fog_near;
    out->fog_far      = g_fog_far;
    out->z_enable     = g_z_enable;
    out->vp_x         = g_vp_x0;
    out->vp_y         = g_vp_y0;
    out->vp_w         = g_vp_x1 - g_vp_x0;
    out->vp_h         = g_vp_y1 - g_vp_y0;

    for (i = 0; i < N3D_MAX_MODELS; i++) {
        if (!Native3D_ModelExists(i))
            continue;
        out->model_used[i]      = 1;
        out->model_nverts[i]    = g_models[i].nverts;
        out->model_nfaces[i]    = g_models[i].nfaces;
        out->model_radius[i]    = g_models[i].radius;
        out->model_two_sided[i] = (g_models[i].flags & 0x01) ? 1 : 0;
    }
}

/* 行列・投影・モデルを初期状態へ。Init から呼ばれる。 */
void Native3D_ResetGeometry(void)
{
    int i;

    sin_init();
    for (i = 0; i < N3D_MAT_SLOTS; i++)
        Native3D_MatIdent(i);
    g_view_slot = 0;
    g_proj_cx = 128;
    g_proj_cy = 128;
    g_proj_dist = 256;
    g_proj_near = FX_ONE;

    Native3D_SetLight(0, -11585, -11585, 80);   /* 斜め上から */
    Native3D_SetFog(0, 0, 0);
    g_z_enable = 1;

    for (i = 0; i < N3D_MAX_MODELS; i++)
        Native3D_ModelFree(i);
}

/* ---------------------------------------------------------------------- *
 * セーブステート用のジオメトリ状態
 *
 * 行列レジスタやモデルはゲストのコマンドで変わるエミュレート状態なので、
 * 保存しないとロード後に描けなくなる (モデルは普通起動時に 1 度しか送られない)。
 * また runahead/rewind で巻き戻したあと、MAT_MUL で積み上げる行列が「未来」の
 * 値から計算されてずれる。
 * 並びはホストのネイティブ表現 (他の SFARRAY と同じ扱い)。
 * ---------------------------------------------------------------------- */

typedef struct {
    uint8_t *p;
    uint8_t *end;
    int      ok;
} GeomW;

typedef struct {
    const uint8_t *p;
    const uint8_t *end;
    int            ok;
} GeomR;

static void gw_put(GeomW *w, const void *v, size_t n)
{
    if (!w->ok || (size_t)(w->end - w->p) < n) {
        w->ok = 0;
        return;
    }
    memcpy(w->p, v, n);
    w->p += n;
}

static void gw_i32(GeomW *w, int32_t v) { gw_put(w, &v, sizeof(v)); }

static void gr_get(GeomR *r, void *v, size_t n)
{
    if (!r->ok || (size_t)(r->end - r->p) < n) {
        r->ok = 0;
        memset(v, 0, n);
        return;
    }
    memcpy(v, r->p, n);
    r->p += n;
}

static int32_t gr_i32(GeomR *r) { int32_t v; gr_get(r, &v, sizeof(v)); return v; }

void Native3D_SaveGeometry(uint8_t *buf, size_t size)
{
    GeomW w;
    int i;

    if (!buf || size < 4)
        return;
    memset(buf, 0, size);   /* 未使用部分を 0 にしてステートを決定的にする */
    w.p = buf;
    w.end = buf + size;
    w.ok = 1;

    gw_i32(&w, (int32_t)N3D_GEOM_STATE_MAGIC);
    gw_put(&w, g_mat, sizeof(g_mat));
    gw_i32(&w, g_view_slot);
    gw_i32(&w, g_proj_cx);
    gw_i32(&w, g_proj_cy);
    gw_i32(&w, g_proj_dist);
    gw_i32(&w, g_proj_near);
    gw_put(&w, g_light, sizeof(g_light));
    gw_i32(&w, g_ambient);
    gw_i32(&w, g_fog_color);
    gw_i32(&w, g_fog_near);
    gw_i32(&w, g_fog_far);
    gw_i32(&w, g_z_enable);
    gw_i32(&w, g_vp_x0);
    gw_i32(&w, g_vp_y0);
    gw_i32(&w, g_vp_x1);
    gw_i32(&w, g_vp_y1);

    for (i = 0; i < N3D_MAX_MODELS; i++) {
        const N3DModelSlot *s = &g_models[i];
        int used = Native3D_ModelExists(i);
        gw_i32(&w, used ? s->nverts : 0);
        gw_i32(&w, used ? s->nfaces : 0);
        gw_i32(&w, used ? s->radius : 0);
        gw_i32(&w, used ? s->flags : 0);
        if (used) {
            gw_put(&w, s->verts, sizeof(N3DModelVert) * (size_t)s->nverts);
            gw_put(&w, s->faces, sizeof(N3DFace) * (size_t)s->nfaces);
        }
    }

    if (!w.ok) {
        /* 起こらないはず (大きさは最悪ケースで確保)。中途半端な内容は残さない。 */
        memset(buf, 0, size);
        fprintf(stderr, "[N3D] savestate: geometry does not fit in %u bytes\n",
                (unsigned)size);
    }
}

int Native3D_LoadGeometry(const uint8_t *buf, size_t size)
{
    GeomR r;
    N3DMat mat[N3D_MAT_SLOTS];
    double light[3];
    int32_t view, cx, cy, dist, nearv, amb, fogc, fogn, fogf, zen, x0, y0, x1, y1;
    int i;

    if (!buf || size < 4)
        return 0;
    r.p = buf;
    r.end = buf + size;
    r.ok = 1;

    if ((uint32_t)gr_i32(&r) != N3D_GEOM_STATE_MAGIC)
        return 0;

    gr_get(&r, mat, sizeof(mat));
    view  = gr_i32(&r);
    cx    = gr_i32(&r);
    cy    = gr_i32(&r);
    dist  = gr_i32(&r);
    nearv = gr_i32(&r);
    gr_get(&r, light, sizeof(light));
    amb   = gr_i32(&r);
    fogc  = gr_i32(&r);
    fogn  = gr_i32(&r);
    fogf  = gr_i32(&r);
    zen   = gr_i32(&r);
    x0    = gr_i32(&r);
    y0    = gr_i32(&r);
    x1    = gr_i32(&r);
    y1    = gr_i32(&r);
    if (!r.ok)
        return 0;

    for (i = 0; i < N3D_MAX_MODELS; i++)
        Native3D_ModelFree(i);

    memcpy(g_mat, mat, sizeof(g_mat));
    g_view_slot = mat_ok(view) ? view : 0;
    Native3D_SetProjection(cx, cy, (uint16_t)dist, nearv);
    if (light[0] == light[0] && light[1] == light[1] && light[2] == light[2]) {
        g_light[0] = light[0];
        g_light[1] = light[1];
        g_light[2] = light[2];
    }
    g_ambient = (amb >= 0 && amb <= 255) ? amb : 80;
    Native3D_SetFog((uint16_t)fogc, fogn, fogf);
    g_z_enable = zen ? 1 : 0;
    Native3D_SetViewport(x0, y0, x1 - x0, y1 - y0);

    for (i = 0; i < N3D_MAX_MODELS && r.ok; i++) {
        int32_t nv = gr_i32(&r), nf = gr_i32(&r);
        int32_t radius = gr_i32(&r), flags = gr_i32(&r);
        size_t vb, fb;

        if (nv == 0 && nf == 0)
            continue;
        if (nv <= 0 || nv > N3D_MAX_MODEL_VERTS || nf <= 0 || nf > N3D_MAX_MODEL_FACES)
            break;   /* 壊れている。以降は読まない */
        vb = sizeof(N3DModelVert) * (size_t)nv;
        fb = sizeof(N3DFace) * (size_t)nf;
        if ((size_t)(r.end - r.p) < vb + fb)
            break;
        /* 頂点番号などの検査は ModelSet が行う */
        Native3D_ModelSet(i, nv, nf, (const N3DModelVert *)(const void *)r.p,
                          (const N3DFace *)(const void *)(r.p + vb),
                          (int16_t)radius, (uint16_t)flags);
        r.p += vb + fb;
    }
    return 1;
}
