#ifndef _NATIVE_SPRITE_H
#define _NATIVE_SPRITE_H

#include <stdint.h>
#include <stdbool.h>

/* ネイティブスプライト描画システム
 * エミュレータのスプライトより高速に描画可能
 * 拡大縮小・回転機能付き
 * 512x512x65536色（16ビットカラー）モード対応
 */

/* スプライト構造体 */
typedef struct {
    uint16_t *pixels;        /* スプライトのピクセルデータ（16ビットカラー） */
    int width;              /* 元の幅 */
    int height;             /* 元の高さ */
    int pitch;              /* ピッチ（バイト単位） */
    uint16_t transparent;   /* 透明色（この色の画素は描画しない。0x0000 もキーとして有効） */
} NativeSprite;

/* 描画パラメータ */
typedef struct {
    /* x/y は「ビットマップ上の (center_x, center_y) が画面 (x+center_x, y+center_y)
     * に来る」位置。回転・拡縮・反転の有無に関わらずこの定義で統一されている。 */
    int x;                  /* 描画位置X */
    int y;                  /* 描画位置Y */
    float scale_x;          /* X方向の拡大率（1.0 = 等倍） */
    float scale_y;          /* Y方向の拡大率（1.0 = 等倍） */
    float angle;            /* 回転角度（ラジアン、時計回り） */
    int center_x;           /* 回転中心X（スプライト座標系） */
    int center_y;           /* 回転中心Y（スプライト座標系） */
    bool flip_x;            /* X方向反転 */
    bool flip_y;            /* Y方向反転 */
    uint16_t color_mod;     /* 色調整（0xFFFF = 変更なし） */
    int alpha;              /* アルファ値（0-255、255 = 不透明） */
    int z_order;            /* 表示順序（Z-order、大きい値が前面。昇順に描く） */
    int layer_priority;     /* レイヤー優先度（0=最前面、255=最背面） */
    int blend_mode;         /* 合成モード（0=通常、1=加算、2=減算、3=乗算） */
} SpriteDrawParams;

/* フレームバッファ情報 */
typedef struct {
    uint16_t *buffer;       /* フレームバッファ */
    int width;              /* バッファ幅 */
    int height;             /* バッファ高さ */
    int pitch;              /* ピッチ（バイト単位） */
} FrameBuffer;

/* 初期化・クリーンアップ */
void NativeSprite_Init(void);
void NativeSprite_Cleanup(void);

/* スプライト作成・削除 */
NativeSprite* NativeSprite_Create(int width, int height);
void NativeSprite_Destroy(NativeSprite *sprite);

/* スプライトデータ設定 */
void NativeSprite_SetPixels(NativeSprite *sprite, const uint16_t *pixels, int pitch);
void NativeSprite_SetTransparent(NativeSprite *sprite, uint16_t transparent);

/* フレームバッファ設定 */
void NativeSprite_SetFrameBuffer(const FrameBuffer *fb);

/* スプライト描画（高速版 - 拡大縮小・回転なし） */
void NativeSprite_DrawFast(const NativeSprite *sprite, int x, int y);

/* スプライト描画（拡大縮小対応） */
void NativeSprite_DrawScaled(const NativeSprite *sprite, int x, int y, 
                            float scale_x, float scale_y);

/* スプライト描画（回転対応） */
void NativeSprite_DrawRotated(const NativeSprite *sprite, int x, int y, 
                             float angle, int center_x, int center_y);

/* スプライト描画（全機能対応） */
void NativeSprite_Draw(const NativeSprite *sprite, const SpriteDrawParams *params);

/* 一括描画（複数スプライトを高速に描画） */
void NativeSprite_DrawBatch(const NativeSprite **sprites, 
                           const SpriteDrawParams *params, int count);

/* パフォーマンス統計 */
typedef struct {
    uint64_t draw_calls;
    uint64_t pixels_drawn;
    double avg_time_per_draw;
} SpriteStats;

void NativeSprite_GetStats(SpriteStats *stats);
void NativeSprite_ResetStats(void);

/* 前回呼び出し以降に書き換えた行範囲 [*y0, *y1) を返してリセットする。
 * 何も描いていなければ 0 を返す。 */
int NativeSprite_TakeTouchedRows(int *y0, int *y1);

#endif /* _NATIVE_SPRITE_H */

