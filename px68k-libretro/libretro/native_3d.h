#ifndef _NATIVE_3D_H
#define _NATIVE_3D_H

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>
#include "native_sprite.h"  /* FrameBuffer 型を共用 */

/*
 * N3D — ネイティブ 3D 描画システム
 *
 * X68000 側は行列とポリゴンを一切自前で処理せず、モデル・行列・描画リストを
 * RAM に置いてポインタを MMIO (0xeb5000) に渡すだけ。変換とラスタライズは
 * すべてこちら（ホスト）で行い、nspr と同じ ScrBuf (RGB565) へ直接描く。
 *
 * このヘッダはラスタライザ側の API。MMIO デコードは x68k/native_3d_io.c。
 *
 * 段階:
 *   P1 画面座標で渡された凸ポリゴンの塗りつぶしと線
 *   P2 行列ユニットとモデル変換
 *   P3 (現在) Z バッファ・ニアクリップ・シェーディング・フォグ
 */

/* クリップ後の最大頂点数（4 頂点面をニア平面で切ると最大 6、余裕を見て 8） */
#define N3D_MAX_POLY_VERTS 8

/* ポリゴンフラグ（ゲスト側の n3d_prim.flags とビット位置を合わせること） */
#define N3D_PF_ADD       0x02  /* 加算合成 */
#define N3D_PF_WIRE      0x04  /* 輪郭線のみ */
#define N3D_PF_NOZTEST   0x10  /* Z テストをしない（常に上書き） */
#define N3D_PF_NOZWRITE  0x20  /* Z を書かない（半透明・加算はこちら） */

/* 深度キー。near/z を 0..N3D_ZMAX に写したもので、値が大きいほど手前。
 * 1/z は画面空間で線形なので、スキャンラインでそのまま補間できる。
 * 内部は 24bit (Z バッファは 32bit 幅で保持)。16bit では near=1.0 のとき
 * z が数百を超えると数十段階しか区別できず、遠方で Z ファイティングが起きる。
 * ゲストとやり取りする深度 (DRAW_PRIMS の depth、XFORM_POINTS の出力) は
 * 従来どおり 16bit で、N3D_DEPTH16_TO_KEY / N3D_KEY_TO_DEPTH16 で変換する。 */
#define N3D_ZMAX 0xffffffu
#define N3D_DEPTH16_TO_KEY(d)  ((((uint32_t)(d) & 0xffffu) << 8) | (((uint32_t)(d) & 0xffffu) >> 8))
#define N3D_KEY_TO_DEPTH16(k)  ((uint16_t)((uint32_t)(k) >> 8))

/* 画面座標の飽和範囲 (±2^20 画素)。ラスタライズの固定小数点演算が
 * 64bit に収まるよう、投影結果と多角形の頂点をこの範囲に収める。 */
#define N3D_SCREEN_LIMIT (1 << 20)

typedef struct {
    int32_t x, y;           /* 画面座標 (整数ピクセル) */
    uint32_t z;             /* 深度キー 0..N3D_ZMAX */
} N3DVertex;

typedef struct {
    int       nv;                           /* 3..N3D_MAX_POLY_VERTS */
    N3DVertex v[N3D_MAX_POLY_VERTS];
    uint16_t  color;                        /* RGB565 */
    uint8_t   flags;                        /* N3D_PF_* */
    uint8_t   alpha;                        /* 0-255 (255 = 不透明) */
} N3DPoly;

/* 初期化・後始末 */
void Native3D_Init(void);
void Native3D_Cleanup(void);

/* 出力先。nspr と同じ ScrBuf を指す。pitch は FULLSCREEN_WIDTH*2 固定であり、
 * retrow*2 を渡してはいけない（行アドレスがずれて絵が斜めにシアーする）。 */
void Native3D_SetFrameBuffer(const FrameBuffer *fb);

/* 描画矩形。ここから外へは 1 画素も書かない。 */
void Native3D_SetViewport(int x, int y, int w, int h);

/* 描画矩形を単色で塗り、Z バッファを最遠で初期化する */
void Native3D_Clear(uint16_t color);

/* Z バッファの有効・無効 */
void Native3D_SetZEnable(int on);

/* 凸ポリゴンの塗りつぶし（頂点は時計回り・反時計回りどちらでもよい） */
void Native3D_DrawPoly(const N3DPoly *p);

/* 線分（ワイヤーフレーム、レーザー弾条用） */
void Native3D_DrawLine(int x0, int y0, int x1, int y1,
                       uint16_t color, uint8_t alpha, uint8_t flags);

/* ------------------------------------------------------------------ *
 * P2: 行列ユニットとモデル
 * ------------------------------------------------------------------ */

#define N3D_MAT_SLOTS   16
#define N3D_MAX_MODELS  128
#define N3D_MAX_MODEL_VERTS 1024   /* 1 モデルの頂点数の上限 */
#define N3D_MAX_MODEL_FACES 1024   /* 1 モデルの面数の上限 */

/* 3x4 行優先の Q16.16 アフィン行列。
 * p' = R*p + T で、m[0..2]=R の 1 行目, m[3]=T.x, m[4..6],m[7]=T.y, ... */
typedef struct { int32_t m[12]; } N3DMat;

typedef struct { int16_t x, y, z; } N3DModelVert;

typedef struct {
    uint8_t  nv;        /* 3 または 4 */
    uint8_t  fflags;    /* bit0=発光(ライティング無視), bit1=加算, bit2=ワイヤ */
    uint16_t color;     /* RGB565 */
    int16_t  nx, ny, nz;/* 面法線 Q1.14（P3 のライティング用） */
    uint16_t idx[4];
} N3DFace;

#define N3D_FF_EMISSIVE 0x01
#define N3D_FF_ADD      0x02
#define N3D_FF_WIRE     0x04

/* 行列レジスタファイル */
void Native3D_MatIdent(int dst);
void Native3D_MatLoad(int dst, const N3DMat *src);
void Native3D_MatStore(int src, N3DMat *out);
void Native3D_MatMul(int dst, int src);   /* dst = dst ∘ src (src を先に適用) */
void Native3D_MatTRS(int dst, uint16_t rx, uint16_t ry, uint16_t rz,
                     int32_t tx, int32_t ty, int32_t tz, uint16_t scale_q8);
/* レジスタを使わず、その場の行列を組み立てる（描画リストの各要素用） */
void Native3D_MakeTRS(N3DMat *out, uint16_t rx, uint16_t ry, uint16_t rz,
                      int32_t tx, int32_t ty, int32_t tz, uint16_t scale_q8);
/* eye/at/up を Q16.16 で 9 個 */
void Native3D_MatLookAt(int dst, const int32_t *eye_at_up);

/* 平行光源（カメラ空間、Q1.14）と環境光（0-255） */
void Native3D_SetLight(int16_t x, int16_t y, int16_t z, uint8_t ambient);

/* フォグ。near/far は Q16.16 のカメラ空間 z。far <= near で無効。 */
void Native3D_SetFog(uint16_t color, int32_t near_q16, int32_t far_q16);

/* 画面座標の頭打ち。int16 の端で飽和させると、呼び出し側が +1 した
 * だけで符号が反転して画面全体を覆うポリゴンになる。 */
#define N3D_XFORM_CLAMP 16000

/* ワールド座標の点列をカメラ空間へ変換し、画面座標と深度キーを返す。
 * 星空・当たり判定・ロックオン枠に使う。返り値は可視だった点の数。 */
typedef struct {
    int32_t x, y, z;    /* 入力: ワールド Q16.16 */
} N3DPointIn;

typedef struct {
    int16_t sx, sy;     /* 出力: 画面座標 */
    uint16_t depth;     /* 出力: 深度キー。0 = ニアより手前で不可視 */
} N3DPointOut;

int Native3D_XformPoints(const N3DPointIn *in, N3DPointOut *out, int count);
/* 以後の描画で使うビュー行列のスロットを指定する */
void Native3D_SetViewMatrix(int slot);

/* 投影。dist は焦点距離 Q8.8（画素）。near は Q16.16。 */
void Native3D_SetProjection(int cx, int cy, uint16_t dist_q8, int32_t near_q16);

/* モデル。verts/faces はホスト側のネイティブ並びで渡す（呼び出し側が
 * ゲスト RAM のバイト順を解いてから渡すこと）。内部でコピーを保持する。 */
int  Native3D_ModelSet(int id, int nverts, int nfaces,
                       const N3DModelVert *verts, const N3DFace *faces,
                       int16_t radius, uint16_t flags);
void Native3D_ModelFree(int id);
int  Native3D_ModelExists(int id);

/* モデル 1 体を現在のビュー行列と与えられたモデル行列で描く。
 * 実際のラスタライズはせず、画面座標のポリゴンを out[] に書き出す。
 * 返り値は書き出した面数。P1 の描画キューにそのまま積める形。 */
int Native3D_BuildModelPolys(int model_id, const N3DMat *model_mat,
                             uint16_t color_mod, uint8_t alpha, uint8_t flags,
                             N3DPoly *out, int out_max);

/* 行列・投影・モデルを初期状態へ戻す */
void Native3D_ResetGeometry(void);

/* 描画矩形の Z バッファだけを最遠 (0) にする */
void Native3D_ClearZ(void);

/* セーブステート用: 行列レジスタ・ビュー・投影・ライト・フォグ・Z 有効・
 * 描画矩形・全モデルを固定長バッファへ書き出す / 復元する。
 * 大きさは最悪ケース (全スロットが上限サイズのモデル) で固定。 */
#define N3D_GEOM_STATE_HDR_SIZE 4096
#define N3D_GEOM_STATE_SIZE \
    (N3D_GEOM_STATE_HDR_SIZE + N3D_MAX_MODELS * \
     (16 + N3D_MAX_MODEL_VERTS * sizeof(N3DModelVert) + \
      N3D_MAX_MODEL_FACES * sizeof(N3DFace)))
#define N3D_GEOM_STATE_MAGIC 0x3147334eu   /* 'N3G1' (LE) */
void Native3D_SaveGeometry(uint8_t *buf, size_t size);
/* 0 = 先頭に magic が無い (保存されていない) ので何もしなかった */
int  Native3D_LoadGeometry(const uint8_t *buf, size_t size);

/* ------------------------------------------------------------------ *
 * 観測用（ARCL の x68k_n3d ツールが読む）
 * ------------------------------------------------------------------ */

typedef struct {
    int32_t  view_mat[12];      /* 現在のビュー行列 (Q16.16) */
    int      view_slot;
    int      proj_cx, proj_cy;
    int      proj_dist_q8;
    int32_t  proj_near;
    int      light_x, light_y, light_z;   /* Q1.14 */
    int      ambient;
    uint16_t fog_color;
    int32_t  fog_near, fog_far;
    int      z_enable;
    int      vp_x, vp_y, vp_w, vp_h;
    int      model_used[N3D_MAX_MODELS];
    int      model_nverts[N3D_MAX_MODELS];
    int      model_nfaces[N3D_MAX_MODELS];
    int      model_radius[N3D_MAX_MODELS];
    int      model_two_sided[N3D_MAX_MODELS];
} N3DGeomState;

void Native3D_GetGeomState(N3DGeomState *out);

/* N3D clock / diagnostics. All calls run under the emulator lock. */
#define N3D_DEBUG_WIRE 1
#define N3D_DEBUG_BOUNDS 2
typedef struct {
    uint64_t emulated_us, submitted, displayed, superseded;
    double update_fps, emulated_fps, last_interval_ms, max_interval_ms;
    double raster_ms, max_raster_ms;
    unsigned debug_flags;
} N3DPerfState;
void Native3DIO_Tick(double fps);
void Native3DIO_GetPerfState(N3DPerfState *out);
int Native3D_BuildBoundsPolys(int id, const N3DMat *model_mat,
                             N3DPoly *out, int capacity);

/* 前回呼び出し以降に書き換えた行範囲 [*y0, *y1) を返してリセットする。
 * 何も描いていなければ 0 を返す。 */
int Native3D_TakeTouchedRows(int *y0, int *y1);

/* 直前の Flush で実際に塗った面数・画素数（性能計測用） */
uint32_t Native3D_GetPolyCount(void);
uint32_t Native3D_GetPixelCount(void);
void     Native3D_ResetCounters(void);

#endif /* _NATIVE_3D_H */
