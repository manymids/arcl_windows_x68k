/*
 * Native Sprite Rendering System
 * ネイティブコードでフレームバッファに直接スプライトを描画
 * エミュレータのスプライトより高速に描画可能
 * 拡大縮小・回転機能付き
 * 512x512x65536色（16ビットカラー）モード対応
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <stdint.h>
#include <stdbool.h>

#include "common.h"
#include "native_sprite.h"
#include "windraw.h"

/* フレームバッファ情報 */
static FrameBuffer g_framebuffer = { NULL, 0, 0, 0 };

/* パフォーマンス統計 */
static SpriteStats g_stats = { 0, 0, 0.0 };

/* 描画で書き換えたフレームバッファの行範囲 [g_touch_y0, g_touch_y1)。
 * ScrBuf は変化のない行をエミュレータが描き直さないので、ここに描いた行は
 * 次フレームで描き直させる必要がある (windraw.c が TextDirtyLine に反映する)。 */
static int g_touch_y0 = 0x7fffffff, g_touch_y1 = 0;

static inline void touch_rows(int y0, int y1)
{
    if (y0 < g_touch_y0) g_touch_y0 = y0;
    if (y1 > g_touch_y1) g_touch_y1 = y1;
}

int NativeSprite_TakeTouchedRows(int *y0, int *y1)
{
    int any = g_touch_y1 > g_touch_y0;
    if (y0) *y0 = g_touch_y0;
    if (y1) *y1 = g_touch_y1;
    g_touch_y0 = 0x7fffffff;
    g_touch_y1 = 0;
    return any;
}

/* 高速な整数除算のための固定小数点計算 */
#define FIXED_SHIFT 16
#define FIXED_ONE (1 << FIXED_SHIFT)

/* RGB565カラー操作 */
static inline uint16_t blend_color(uint16_t src, uint16_t dst, int alpha)
{
    if (alpha >= 255)
        return src;
    if (alpha <= 0)
        return dst;
    
    /* アルファブレンディング */
    int src_r = (src >> 11) & 0x1F;
    int src_g = (src >> 5) & 0x3F;
    int src_b = src & 0x1F;
    
    int dst_r = (dst >> 11) & 0x1F;
    int dst_g = (dst >> 5) & 0x3F;
    int dst_b = dst & 0x1F;
    
    int r = (src_r * alpha + dst_r * (255 - alpha)) / 255;
    int g = (src_g * alpha + dst_g * (255 - alpha)) / 255;
    int b = (src_b * alpha + dst_b * (255 - alpha)) / 255;
    
    return (r << 11) | (g << 5) | b;
}

/* 合成モード別のカラー操作 */
static inline uint16_t blend_color_mode(uint16_t src, uint16_t dst, int alpha, int blend_mode)
{
    if (alpha <= 0)
        return dst;
    
    int src_r = (src >> 11) & 0x1F;
    int src_g = (src >> 5) & 0x3F;
    int src_b = src & 0x1F;
    
    int dst_r = (dst >> 11) & 0x1F;
    int dst_g = (dst >> 5) & 0x3F;
    int dst_b = dst & 0x1F;
    
    int r, g, b;
    
    switch (blend_mode) {
        case 1: /* 加算合成 */
            r = src_r + dst_r;
            g = src_g + dst_g;
            b = src_b + dst_b;
            if (r > 31) r = 31;
            if (g > 63) g = 63;
            if (b > 31) b = 31;
            /* アルファでブレンド */
            r = (r * alpha + dst_r * (255 - alpha)) / 255;
            g = (g * alpha + dst_g * (255 - alpha)) / 255;
            b = (b * alpha + dst_b * (255 - alpha)) / 255;
            break;
            
        case 2: /* 減算合成 */
            r = dst_r - src_r;
            g = dst_g - src_g;
            b = dst_b - src_b;
            if (r < 0) r = 0;
            if (g < 0) g = 0;
            if (b < 0) b = 0;
            /* アルファでブレンド */
            r = (r * alpha + dst_r * (255 - alpha)) / 255;
            g = (g * alpha + dst_g * (255 - alpha)) / 255;
            b = (b * alpha + dst_b * (255 - alpha)) / 255;
            break;
            
        case 3: /* 乗算合成 */
            r = (src_r * dst_r) / 31;
            g = (src_g * dst_g) / 63;
            b = (src_b * dst_b) / 31;
            /* アルファでブレンド */
            r = (r * alpha + dst_r * (255 - alpha)) / 255;
            g = (g * alpha + dst_g * (255 - alpha)) / 255;
            b = (b * alpha + dst_b * (255 - alpha)) / 255;
            break;
            
        default: /* 通常（アルファブレンディング） */
            return blend_color(src, dst, alpha);
    }
    
    return (r << 11) | (g << 5) | b;
}

void NativeSprite_Init(void)
{
    memset(&g_framebuffer, 0, sizeof(g_framebuffer));
    memset(&g_stats, 0, sizeof(g_stats));
}

void NativeSprite_Cleanup(void)
{
    /* クリーンアップ処理（必要に応じて） */
}

NativeSprite* NativeSprite_Create(int width, int height)
{
    NativeSprite *sprite = (NativeSprite*)malloc(sizeof(NativeSprite));
    if (!sprite)
        return NULL;
    
    sprite->width = width;
    sprite->height = height;
    sprite->pitch = width * 2; /* 16ビット = 2バイト */
    sprite->pixels = (uint16_t*)malloc(width * height * 2);
    sprite->transparent = 0;
    
    if (!sprite->pixels) {
        free(sprite);
        return NULL;
    }
    
    memset(sprite->pixels, 0, width * height * 2);
    return sprite;
}

void NativeSprite_Destroy(NativeSprite *sprite)
{
    if (sprite) {
        if (sprite->pixels)
            free(sprite->pixels);
        free(sprite);
    }
}

void NativeSprite_SetPixels(NativeSprite *sprite, const uint16_t *pixels, int pitch)
{
    if (!sprite || !pixels)
        return;
    
    int copy_pitch = (pitch > 0) ? pitch : (sprite->width * 2);
    uint8_t *dst = (uint8_t*)sprite->pixels;
    const uint8_t *src = (const uint8_t*)pixels;
    
    for (int y = 0; y < sprite->height; y++) {
        memcpy(dst, src, sprite->width * 2);
        dst += sprite->pitch;
        src += copy_pitch;
    }
}

void NativeSprite_SetTransparent(NativeSprite *sprite, uint16_t transparent)
{
    if (sprite)
        sprite->transparent = transparent;
}

void NativeSprite_SetFrameBuffer(const FrameBuffer *fb)
{
    if (fb) {
        g_framebuffer = *fb;
    }
}

/* 高速描画（拡大縮小・回転なし） */
void NativeSprite_DrawFast(const NativeSprite *sprite, int x, int y)
{
    if (!sprite || !g_framebuffer.buffer)
        return;
    
    /* クリッピング */
    int src_x = 0, src_y = 0;
    int dst_x = x, dst_y = y;
    int width = sprite->width;
    int height = sprite->height;
    
    if (dst_x < 0) {
        src_x = -dst_x;
        width -= src_x;
        dst_x = 0;
    }
    if (dst_y < 0) {
        src_y = -dst_y;
        height -= src_y;
        dst_y = 0;
    }
    if (dst_x + width > g_framebuffer.width)
        width = g_framebuffer.width - dst_x;
    if (dst_y + height > g_framebuffer.height)
        height = g_framebuffer.height - dst_y;
    
    if (width <= 0 || height <= 0)
        return;
    touch_rows(dst_y, dst_y + height);

    /* 描画 */
    uint16_t *dst = g_framebuffer.buffer + dst_y * (g_framebuffer.pitch / 2) + dst_x;
    const uint16_t *src = sprite->pixels + src_y * sprite->width + src_x;
    int dst_pitch = g_framebuffer.pitch / 2;
    
    /* 透明色は必ずキーとして比較する。
     * DrawScaled / フル変換経路は transparent==0 でも 0x0000 をキー扱いするため、
     * ここだけ memcpy にすると「等倍のときだけ黒が不透明」という不整合になる。 */
    for (int y = 0; y < height; y++) {
        for (int x = 0; x < width; x++) {
            uint16_t pixel = src[x];
            if (pixel != sprite->transparent)
                dst[x] = pixel;
        }
        dst += dst_pitch;
        src += sprite->width;
    }
    
    g_stats.draw_calls++;
    g_stats.pixels_drawn += width * height;
}

/* 拡大縮小描画 */
void NativeSprite_DrawScaled(const NativeSprite *sprite, int x, int y, 
                            float scale_x, float scale_y)
{
    if (!sprite || !g_framebuffer.buffer || scale_x <= 0 || scale_y <= 0)
        return;
    
    int dst_width = (int)(sprite->width * scale_x);
    int dst_height = (int)(sprite->height * scale_y);
    
    if (dst_width <= 0 || dst_height <= 0)
        return;
    
    /* クリッピング */
    int clip_x = 0, clip_y = 0;
    int clip_w = dst_width, clip_h = dst_height;
    
    if (x < 0) {
        clip_x = -x;
        clip_w -= clip_x;
        x = 0;
    }
    if (y < 0) {
        clip_y = -y;
        clip_h -= clip_y;
        y = 0;
    }
    if (x + clip_w > g_framebuffer.width)
        clip_w = g_framebuffer.width - x;
    if (y + clip_h > g_framebuffer.height)
        clip_h = g_framebuffer.height - y;
    
    if (clip_w <= 0 || clip_h <= 0)
        return;
    touch_rows(y, y + clip_h);

    /* 固定小数点計算 */
    int src_step_x = (int)((sprite->width << FIXED_SHIFT) / dst_width);
    int src_step_y = (int)((sprite->height << FIXED_SHIFT) / dst_height);
    int src_y = clip_y * src_step_y;
    
    uint16_t *dst = g_framebuffer.buffer + y * (g_framebuffer.pitch / 2) + x;
    int dst_pitch = g_framebuffer.pitch / 2;
    
    for (int dy = 0; dy < clip_h; dy++) {
        int src_y_int = (src_y >> FIXED_SHIFT);
        if (src_y_int >= sprite->height)
            src_y_int = sprite->height - 1;
        
        const uint16_t *src_line = sprite->pixels + src_y_int * sprite->width;
        int src_x = clip_x * src_step_x;
        
        for (int dx = 0; dx < clip_w; dx++) {
            int src_x_int = (src_x >> FIXED_SHIFT);
            if (src_x_int >= sprite->width)
                src_x_int = sprite->width - 1;
            
            uint16_t pixel = src_line[src_x_int];
            if (pixel != sprite->transparent)
                dst[dx] = pixel;
            
            src_x += src_step_x;
        }
        
        dst += dst_pitch;
        src_y += src_step_y;
    }
    
    g_stats.draw_calls++;
    g_stats.pixels_drawn += clip_w * clip_h;
}

/* 変換後の 4 隅から描画範囲を求め、フレームバッファでクリップする。
 * 端は floor / ceil で外側へ丸める (以前の (int) は 0 方向への切り捨てで、
 * 負側の辺の画素列を落とすことがあった)。範囲内でもテクスチャ外の画素は
 * 呼び出し側の範囲判定で描かれないので、外側へ広げても結果は変わらない。
 * 空なら *min_x > *max_x になる。 */
static void sprite_bbox(const NativeSprite *sprite, int x, int y,
                        int center_x, int center_y,
                        float m00, float m01, float m10, float m11,
                        int *min_x, int *min_y, int *max_x, int *max_y)
{
    float fx0 = 0.0f, fy0 = 0.0f, fx1 = 0.0f, fy1 = 0.0f;
    int i;

    for (i = 0; i < 4; i++) {
        float px = (float)(((i & 1) ? sprite->width : 0) - center_x);
        float py = (float)(((i & 2) ? sprite->height : 0) - center_y);
        float cx = px * m00 + py * m01;
        float cy = px * m10 + py * m11;
        if (i == 0 || cx < fx0) fx0 = cx;
        if (i == 0 || cx > fx1) fx1 = cx;
        if (i == 0 || cy < fy0) fy0 = cy;
        if (i == 0 || cy > fy1) fy1 = cy;
    }

    *min_x = (int)floorf(fx0) + center_x + x;
    *max_x = (int)ceilf(fx1) + center_x + x;
    *min_y = (int)floorf(fy0) + center_y + y;
    *max_y = (int)ceilf(fy1) + center_y + y;

    if (*min_x < 0) *min_x = 0;
    if (*min_y < 0) *min_y = 0;
    if (*max_x >= g_framebuffer.width)  *max_x = g_framebuffer.width - 1;
    if (*max_y >= g_framebuffer.height) *max_y = g_framebuffer.height - 1;
}

/* 回転描画 */
void NativeSprite_DrawRotated(const NativeSprite *sprite, int x, int y, 
                             float angle, int center_x, int center_y)
{
    if (!sprite || !g_framebuffer.buffer)
        return;
    
    float cos_a = cosf(angle);
    float sin_a = sinf(angle);
    
    /* 回転後のバウンディングボックスを計算 (NativeSprite_Draw と同じ規則) */
    int min_x, min_y, max_x, max_y;
    sprite_bbox(sprite, x, y, center_x, center_y, cos_a, -sin_a, sin_a, cos_a,
                &min_x, &min_y, &max_x, &max_y);
    
    /* クリッピング */
    if (min_x < 0) min_x = 0;
    if (min_y < 0) min_y = 0;
    if (max_x >= g_framebuffer.width) max_x = g_framebuffer.width - 1;
    if (max_y >= g_framebuffer.height) max_y = g_framebuffer.height - 1;
    
    if (min_x > max_x || min_y > max_y)
        return;
    touch_rows(min_y, max_y + 1);
    
    /* 逆変換で描画 */
    uint16_t *dst = g_framebuffer.buffer + min_y * (g_framebuffer.pitch / 2) + min_x;
    int dst_pitch = g_framebuffer.pitch / 2;
    
    for (int dy = min_y; dy <= max_y; dy++) {
        for (int dx = min_x; dx <= max_x; dx++) {
            /* 回転の逆変換 */
            int px = dx - x - center_x;
            int py = dy - y - center_y;
            
            int src_x = (int)floorf(px * cos_a + py * sin_a) + center_x;
            int src_y = (int)floorf(-px * sin_a + py * cos_a) + center_y;
            
            if (src_x >= 0 && src_x < sprite->width &&
                src_y >= 0 && src_y < sprite->height) {
                uint16_t pixel = sprite->pixels[src_y * sprite->width + src_x];
                if (pixel != sprite->transparent)
                    dst[dx - min_x] = pixel;
            }
        }
        dst += dst_pitch;
    }
    
    g_stats.draw_calls++;
    g_stats.pixels_drawn += (max_x - min_x + 1) * (max_y - min_y + 1);
}

/* 全機能対応描画 */
void NativeSprite_Draw(const NativeSprite *sprite, const SpriteDrawParams *params)
{
    if (!sprite || !params || !g_framebuffer.buffer)
        return;
    
    /* パラメータのデフォルト値 */
    int x = params->x;
    int y = params->y;
    float scale_x = (params->scale_x > 0) ? params->scale_x : 1.0f;
    float scale_y = (params->scale_y > 0) ? params->scale_y : 1.0f;
    float angle = params->angle;
    int center_x = params->center_x;
    int center_y = params->center_y;
    bool flip_x = params->flip_x;
    bool flip_y = params->flip_y;
    int alpha = (params->alpha >= 0 && params->alpha <= 255) ? params->alpha : 255;
    int blend_mode = (params->blend_mode >= 0 && params->blend_mode <= 3) ? params->blend_mode : 0;

    /* α = 0 は完全に透明 (背景のまま)。全画素を計算して捨てるだけなので描かない。 */
    if (alpha <= 0)
        return;
    
    /* 描画原点の定義（全経路で共通）:
     *   ビットマップ上の (center_x, center_y) が画面の (x + center_x, y + center_y) に来る。
     * フル変換経路は元からこの定義。高速経路は左上基準なので、拡大率のぶんを
     * 補正して同じ結果になるようにする（等倍なら補正は 0 で従来と同一）。
     * これを揃えないと alpha / flip / blend の有無だけでスプライトが飛ぶ。 */
    int fast_x = x + center_x - (int)(center_x * scale_x);
    int fast_y = y + center_y - (int)(center_y * scale_y);

    /* 回転・反転・半透明・合成なしなら高速パスに落とせる。
     * blend_mode を条件に含めないと加算合成が黙って無視される。
     * COLOR_MOD は未実装 (色を変えない) なので経路の選択には使わない。
     * 以前は COLOR_MOD != 0xFFFF (リセット値 0 を含む) で、見た目は同じなのに
     * すべて画素ごとに浮動小数を計算する Full 経路に入っていた。 */
    int simple = (angle == 0.0f && !flip_x && !flip_y && alpha == 255 &&
                  blend_mode == 0);

    if (simple && scale_x == 1.0f && scale_y == 1.0f) {
        NativeSprite_DrawFast(sprite, fast_x, fast_y);
        return;
    }

    /* 拡大縮小のみの場合は専用関数を使用 */
    if (simple) {
        NativeSprite_DrawScaled(sprite, fast_x, fast_y, scale_x, scale_y);
        return;
    }
    
    /* 完全な変換行列を計算 */
    float cos_a = cosf(angle);
    float sin_a = sinf(angle);
    
    /* スケールと回転の組み合わせ: M = R(θ) · S · F
     * 反転と拡縮はスプライト自身の座標系で先にかけ、そのあと回転する。
     * 以前は回転後の画面軸で拡縮・反転していた (M = F · S · R) ため、
     *   - X/Y で倍率が違うと、回転させたときにスプライトがせん断されて歪む
     *   - 反転したスプライトが逆向きに回る
     * という問題があった。等倍・反転なしなら両者は同じ結果になる。 */
    float fsx = scale_x * (flip_x ? -1.0f : 1.0f);
    float fsy = scale_y * (flip_y ? -1.0f : 1.0f);
    float m00 = cos_a * fsx;
    float m01 = -sin_a * fsy;
    float m10 = sin_a * fsx;
    float m11 = cos_a * fsy;
    
    /* バウンディングボックス計算 */
    int min_x, min_y, max_x, max_y;
    sprite_bbox(sprite, x, y, center_x, center_y, m00, m01, m10, m11,
                &min_x, &min_y, &max_x, &max_y);
    
    /* クリッピング */
    if (min_x < 0) min_x = 0;
    if (min_y < 0) min_y = 0;
    if (max_x >= g_framebuffer.width) max_x = g_framebuffer.width - 1;
    if (max_y >= g_framebuffer.height) max_y = g_framebuffer.height - 1;
    
    if (min_x > max_x || min_y > max_y)
        return;
    touch_rows(min_y, max_y + 1);
    
    /* 逆変換行列。det = ±Sx·Sy (> 0 の倍率どうしの積) なので 0 にはならないが、
     * 念のため 0 と非有限だけ弾く。以前は |det| < 1e-4 で弾いていたため、
     * X/Y とも倍率 0x0002 以下のとき Full 経路だけ何も描かれなかった。 */
    float det = m00 * m11 - m01 * m10;
    if (det == 0.0f || !isfinite(det))
        return; /* 特異行列 */
    
    float inv_m00 = m11 / det;
    float inv_m01 = -m01 / det;
    float inv_m10 = -m10 / det;
    float inv_m11 = m00 / det;
    
    /* 描画 */
    uint16_t *dst = g_framebuffer.buffer + min_y * (g_framebuffer.pitch / 2) + min_x;
    int dst_pitch = g_framebuffer.pitch / 2;
    
    for (int dy = min_y; dy <= max_y; dy++) {
        for (int dx = min_x; dx <= max_x; dx++) {
            /* 逆変換 */
            int px = dx - x - center_x;
            int py = dy - y - center_y;
            
            float src_x_f = px * inv_m00 + py * inv_m01 + center_x;
            float src_y_f = px * inv_m10 + py * inv_m11 + center_y;
            
            /* 0 方向への切り捨てではなく floor。(int) だと -1 < u < 0 も列 0 に
             * なり、テクスチャの左端・上端だけ 1 テクセル太って見える。 */
            int src_x = (int)floorf(src_x_f);
            int src_y = (int)floorf(src_y_f);
            
            if (src_x >= 0 && src_x < sprite->width &&
                src_y >= 0 && src_y < sprite->height) {
                uint16_t pixel = sprite->pixels[src_y * sprite->width + src_x];
                
                if (pixel != sprite->transparent) {
                    /* 合成モードとアルファブレンディング (COLOR_MOD は未実装) */
                    if (alpha < 255 || blend_mode != 0) {
                        pixel = blend_color_mode(pixel, dst[dx - min_x], alpha, blend_mode);
                    }
                    
                    dst[dx - min_x] = pixel;
                }
            }
        }
        dst += dst_pitch;
    }
    
    g_stats.draw_calls++;
    g_stats.pixels_drawn += (max_x - min_x + 1) * (max_y - min_y + 1);
}

/* 一括描画 */
void NativeSprite_DrawBatch(const NativeSprite **sprites, 
                           const SpriteDrawParams *params, int count)
{
    if (!sprites || !params || count <= 0)
        return;
    
    for (int i = 0; i < count; i++) {
        if (sprites[i])
            NativeSprite_Draw(sprites[i], &params[i]);
    }
}

/* 統計取得 */
void NativeSprite_GetStats(SpriteStats *stats)
{
    if (stats)
        *stats = g_stats;
}

void NativeSprite_ResetStats(void)
{
    memset(&g_stats, 0, sizeof(g_stats));
}

