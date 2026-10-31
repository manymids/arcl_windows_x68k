/*
 * Native Sprite I/O - メモリマッピングされたI/Oインターフェース
 * 
 * X68000のプログラム（エミュレートされる側）からネイティブスプライト機能を
 * 呼び出すためのメモリマッピングされたI/Oレジスタを提供します。
 * 
 * メモリアドレス範囲: 0xeb7000 - 0xeb7fff（BG RAM 0xeb8000-0xec0000 と重ならない）
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "common.h"
#include "../libretro/native_sprite.h"
#include "../libretro/windraw.h"
#include "../libretro/state.h"
#include "../libretro/state_inline.h"

/* ネイティブスプライトI/Oレジスタ領域 */
#define NATIVE_SPRITE_IO_BASE  0xeb7000
#define NATIVE_SPRITE_IO_SIZE  0x1000  /* 4KB */

/* レジスタオフセット定義 */
#define REG_CONTROL        0x000  /* 制御レジスタ */
#define REG_SPRITE_ID     0x002  /* スプライトID */
#define REG_X_POS         0x004  /* X座標 (16bit) */
#define REG_Y_POS         0x006  /* Y座標 (16bit) */
#define REG_SCALE_X       0x008  /* X拡大率 (16bit, 固定小数点 8.8) */
#define REG_SCALE_Y       0x00a  /* Y拡大率 (16bit, 固定小数点 8.8) */
#define REG_ANGLE         0x00c  /* 回転角度 (16bit, 0-360度を0-65535にマッピング) */
#define REG_CENTER_X      0x00e  /* 回転中心X (16bit) */
#define REG_CENTER_Y      0x010  /* 回転中心Y (16bit) */
#define REG_FLAGS         0x012  /* フラグ (bit0: flip_x, bit1: flip_y, bit2: enable) */
#define REG_ALPHA         0x014  /* アルファ値 (8bit) */
#define REG_COLOR_MOD     0x016  /* 色調整 (16bit) */
#define REG_DATA_ADDR     0x018  /* スプライトデータアドレス (24bit) */
#define REG_DATA_WIDTH    0x01c  /* スプライト幅 (16bit) */
#define REG_DATA_HEIGHT   0x01e  /* スプライト高さ (16bit) */
#define REG_TRANSPARENT   0x020  /* 透明色 (16bit) */
#define REG_Z_ORDER       0x024  /* 表示順序 (16bit, 大きい値が前面) */
#define REG_LAYER_PRI     0x028  /* レイヤー優先度 (8bit, 0=最前面, 255=最背面) */
#define REG_BLEND_MODE    0x02a  /* 合成モード (8bit, 0=通常, 1=加算, 2=減算, 3=乗算) */
#define REG_STATUS        0x02c  /* ステータスレジスタ (読み取り専用) */

/* スプライト管理 */
#define MAX_SPRITES 256
static NativeSprite *g_sprites[MAX_SPRITES] = { NULL };
static uint8_t g_sprite_regs[NATIVE_SPRITE_IO_SIZE];
static int g_active_sprite_id = -1;

/* スプライト描画キュー（優先度順にソート） */
typedef struct {
    int sprite_id;
    int z_order;
    SpriteDrawParams params;
} SpriteDrawQueue;

static SpriteDrawQueue g_draw_queue[MAX_SPRITES];
static int g_draw_queue_count = 0;

/* 「提示済み」キュー。
 *
 * コアは表示フレーム末に FLUSH するが、ゲーム側のループが表示フレームと
 * ぴったり同期しているとは限らない。キューを直接 flush すると
 *   - ゲームが 1 フレーム落とした回 → キューが空のまま flush = その回だけ
 *     スプライトが全く出ない (画面が瞬間的に黒くなる)
 *   - 描画途中でフレーム境界をまたいだ回 → 半分だけ出る
 * という「ちらつき」になる。
 *
 * そこでゲームが 1 フレーム分を描き終えた時点で CTRL_PRESENT を書き、
 * そこまでの内容をこちらへ移す。FLUSH は常にこちらを描き、クリアしない。
 * 新しい PRESENT が来なければ前フレームがそのまま保持される。
 *
 * CTRL_PRESENT を一度も使わない既存プログラムは従来どおり直接 flush する。 */
static SpriteDrawQueue g_present_queue[MAX_SPRITES];
static int g_present_count = 0;
static int g_uses_present = 0;

/* セーブステート用バッファ（2MB: ヘッダ + スプライトピクセルデータ） */
#define NATIVE_SPRITE_STATE_BUF_SIZE (2 * 1024 * 1024)
#define NATIVE_SPRITE_STATE_HEADER_SIZE (4 + 256 * 11)  /* used_size(4) + 256*(exists(1)+w(2)+h(2)+trans(2)+pixel_size(4)) */
static uint8_t g_native_sprite_state_buf[NATIVE_SPRITE_STATE_BUF_SIZE];

/* 制御レジスタのビット定義 */
#define CTRL_CREATE_SPRITE    0x01  /* スプライト作成 */
#define CTRL_DESTROY_SPRITE   0x02  /* スプライト削除 */
#define CTRL_UPDATE_SPRITE    0x04  /* スプライト更新 */
#define CTRL_DRAW_SPRITE      0x08  /* スプライト描画（キューに追加） */
#define CTRL_FLUSH_QUEUE      0x20  /* 描画キューをフラッシュ（優先度順に描画） */
#define CTRL_PRESENT          0x40  /* 1フレーム分を描き終えた区切り */
#define CTRL_CLEAR_ALL        0x10  /* 全スプライトクリア */

void NativeSpriteIO_Init(void)
{
    memset(g_sprite_regs, 0, NATIVE_SPRITE_IO_SIZE);
    memset(g_sprites, 0, sizeof(g_sprites));
    memset(g_draw_queue, 0, sizeof(g_draw_queue));
    memset(g_present_queue, 0, sizeof(g_present_queue));
    g_active_sprite_id = -1;
    g_draw_queue_count = 0;
    g_present_count = 0;
    g_uses_present = 0;
}

/* Z-order 昇順。ほぼ整列済みで呼ばれることがあるので早期打ち切りを入れる。 */
static void sort_draw_queue(SpriteDrawQueue *q, int n)
{
    int i, j, swapped;
    for (i = 0; i < n - 1; i++) {
        swapped = 0;
        for (j = 0; j < n - 1 - i; j++) {
            if (q[j].z_order > q[j + 1].z_order) {
                SpriteDrawQueue temp = q[j];
                q[j] = q[j + 1];
                q[j + 1] = temp;
                swapped = 1;
            }
        }
        if (!swapped)
            break;
    }
}

void NativeSpriteIO_Cleanup(void)
{
    int i;
    for (i = 0; i < MAX_SPRITES; i++) {
        if (g_sprites[i]) {
            NativeSprite_Destroy(g_sprites[i]);
            g_sprites[i] = NULL;
        }
    }
}

/* スロットを指定サイズで用意する。
 * 空なら新規作成、既にあってサイズが違えば作り直す（透明色は呼び出し側で再設定）。
 * サイズが同じなら何もしない。成功すると g_sprites[id] != NULL。 */
static int NativeSpriteIO_Reshape(int id, int width, int height)
{
    if (id < 0 || id >= MAX_SPRITES)
        return 0;

    if (g_sprites[id]) {
        if (g_sprites[id]->width == width && g_sprites[id]->height == height)
            return 1;
        NativeSprite_Destroy(g_sprites[id]);
        g_sprites[id] = NULL;
    }

    g_sprites[id] = NativeSprite_Create(width, height);
    return g_sprites[id] != NULL;
}

/* メモリ読み取り */
uint8_t FASTCALL NativeSpriteIO_Read(uint32_t adr)
{
    uint32_t offset = adr - NATIVE_SPRITE_IO_BASE;
    
    if (offset >= NATIVE_SPRITE_IO_SIZE)
        return 0xff;
    
    /* ステータスレジスタは読み取り専用 */
    if (offset == REG_STATUS) {
        uint8_t status = 0;
        if (g_active_sprite_id >= 0 && g_sprites[g_active_sprite_id])
            status |= 0x01; /* スプライト有効 */
        return status;
    }
    
    return g_sprite_regs[offset];
}

/* メモリ書き込み */
void FASTCALL NativeSpriteIO_Write(uint32_t adr, uint8_t data)
{
    uint32_t offset = adr - NATIVE_SPRITE_IO_BASE;
    
    if (offset >= NATIVE_SPRITE_IO_SIZE)
        return;
    
    g_sprite_regs[offset] = data;
    
    /* 制御レジスタへの書き込みで処理を実行 */
    if (offset == REG_CONTROL) {
        uint8_t sprite_id = g_sprite_regs[REG_SPRITE_ID];
        
        if (data & CTRL_CREATE_SPRITE) {
            /* スプライト作成（既存スロットへの CREATE はサイズ変更として扱う） */
            if (sprite_id < MAX_SPRITES) {
                uint16_t width = (g_sprite_regs[REG_DATA_WIDTH] << 8) | g_sprite_regs[REG_DATA_WIDTH + 1];
                uint16_t height = (g_sprite_regs[REG_DATA_HEIGHT] << 8) | g_sprite_regs[REG_DATA_HEIGHT + 1];

                if (width > 0 && width <= 512 && height > 0 && height <= 512) {
                    if (NativeSpriteIO_Reshape(sprite_id, width, height)) {
                        g_active_sprite_id = sprite_id;
                        /* 透明色を設定 */
                        uint16_t transparent = (g_sprite_regs[REG_TRANSPARENT] << 8) | g_sprite_regs[REG_TRANSPARENT + 1];
                        NativeSprite_SetTransparent(g_sprites[sprite_id], transparent);
                    }
                }
            }
            /* 制御ビットをクリア */
            g_sprite_regs[REG_CONTROL] &= ~CTRL_CREATE_SPRITE;
        }
        
        if (data & CTRL_DESTROY_SPRITE) {
            /* スプライト削除 */
            if (sprite_id < MAX_SPRITES && g_sprites[sprite_id]) {
                NativeSprite_Destroy(g_sprites[sprite_id]);
                g_sprites[sprite_id] = NULL;
                if (g_active_sprite_id == sprite_id)
                    g_active_sprite_id = -1;
            }
            g_sprite_regs[REG_CONTROL] &= ~CTRL_DESTROY_SPRITE;
        }
        
        if (data & CTRL_UPDATE_SPRITE) {
            /* スプライトデータ更新
             * DATA_WIDTH/HEIGHT が現在のスプライトと違う場合はサイズ変更を伴う
             * 差し替えとして扱う（アニメのコマごとに絵の大きさが変わるケース）。
             * ここでレジスタを無視して古い W/H のまま転送すると、ストライドが
             * ずれて絵が斜めに崩れ、元データより大きいと範囲外読みになる。 */
            if (sprite_id < MAX_SPRITES && g_sprites[sprite_id]) {
                uint32_t data_addr = (g_sprite_regs[REG_DATA_ADDR] << 16) |
                                    (g_sprite_regs[REG_DATA_ADDR + 1] << 8) |
                                    g_sprite_regs[REG_DATA_ADDR + 2];
                uint16_t req_w = (g_sprite_regs[REG_DATA_WIDTH] << 8) | g_sprite_regs[REG_DATA_WIDTH + 1];
                uint16_t req_h = (g_sprite_regs[REG_DATA_HEIGHT] << 8) | g_sprite_regs[REG_DATA_HEIGHT + 1];
                uint16_t width, height;

                if (req_w > 0 && req_w <= 512 && req_h > 0 && req_h <= 512 &&
                    (req_w != g_sprites[sprite_id]->width ||
                     req_h != g_sprites[sprite_id]->height)) {
                    uint16_t keep = g_sprites[sprite_id]->transparent;
                    if (NativeSpriteIO_Reshape(sprite_id, req_w, req_h))
                        NativeSprite_SetTransparent(g_sprites[sprite_id], keep);
                }
                if (g_sprites[sprite_id]) {
                    width = g_sprites[sprite_id]->width;
                    height = g_sprites[sprite_id]->height;
                    (void)height;

                    /* X68000のメモリからスプライトデータを読み込む */
                    extern uint8_t *MEM;
                    if (data_addr < 0xc00000) { /* RAM領域 */
                        const uint16_t *src = (const uint16_t*)(MEM + data_addr);
                        NativeSprite_SetPixels(g_sprites[sprite_id], src, width * 2);
                    }
                }
            }
            g_sprite_regs[REG_CONTROL] &= ~CTRL_UPDATE_SPRITE;
        }
        
        if (data & CTRL_DRAW_SPRITE) {
            /* スプライト描画（キューに追加） */
            if (sprite_id < MAX_SPRITES && g_sprites[sprite_id] &&
                g_draw_queue_count < MAX_SPRITES) {
                SpriteDrawParams params;

#ifdef NSPR_DEBUG_LOG
                {
                    extern uint32_t HOGEvline; /* real name of vline, see winx68k.h */
                    fprintf(stderr, "[NSPR] QUEUE id=%d vline=%u queue_before=%d\n",
                            sprite_id, HOGEvline, g_draw_queue_count);
                }
#endif

                /* レジスタからパラメータを読み込む
                 * X/Y は画面外にはみ出す場合があるので int16 として符号拡張する。
                 * uint16 のままだと左端・上端で巨大な正座標になり、
                 * 拡大スプライトが矩形の欠片だけ見える不具合になる。 */
                params.x = (int16_t)((g_sprite_regs[REG_X_POS] << 8) | g_sprite_regs[REG_X_POS + 1]);
                params.y = (int16_t)((g_sprite_regs[REG_Y_POS] << 8) | g_sprite_regs[REG_Y_POS + 1]);
                
                /* 拡大率（固定小数点 8.8形式） */
                uint16_t scale_x_raw = (g_sprite_regs[REG_SCALE_X] << 8) | g_sprite_regs[REG_SCALE_X + 1];
                uint16_t scale_y_raw = (g_sprite_regs[REG_SCALE_Y] << 8) | g_sprite_regs[REG_SCALE_Y + 1];
                params.scale_x = scale_x_raw / 256.0f;
                params.scale_y = scale_y_raw / 256.0f;
                
                /* 回転角度（0-65535を0-360度にマッピング） */
                uint16_t angle_raw = (g_sprite_regs[REG_ANGLE] << 8) | g_sprite_regs[REG_ANGLE + 1];
                params.angle = (angle_raw / 65535.0f) * 6.28318f; /* ラジアンに変換 */
                
                params.center_x = (g_sprite_regs[REG_CENTER_X] << 8) | g_sprite_regs[REG_CENTER_X + 1];
                params.center_y = (g_sprite_regs[REG_CENTER_Y] << 8) | g_sprite_regs[REG_CENTER_Y + 1];
                
                uint8_t flags = g_sprite_regs[REG_FLAGS];
                params.flip_x = (flags & 0x01) != 0;
                params.flip_y = (flags & 0x02) != 0;
                
                params.alpha = g_sprite_regs[REG_ALPHA];
                params.color_mod = (g_sprite_regs[REG_COLOR_MOD] << 8) | g_sprite_regs[REG_COLOR_MOD + 1];
                
                /* 表示順序（Z-order） */
                params.z_order = (g_sprite_regs[REG_Z_ORDER] << 8) | g_sprite_regs[REG_Z_ORDER + 1];
                
                /* レイヤー優先度（エミュレータ要素との関係） */
                params.layer_priority = g_sprite_regs[REG_LAYER_PRI];
                
                /* 合成モード */
                params.blend_mode = g_sprite_regs[REG_BLEND_MODE];
                
                /* 描画有効フラグをチェック */
                if (flags & 0x04) {
                    /* キューに追加 */
                    g_draw_queue[g_draw_queue_count].sprite_id = sprite_id;
                    g_draw_queue[g_draw_queue_count].z_order = params.z_order;
                    g_draw_queue[g_draw_queue_count].params = params;
                    g_draw_queue_count++;
                }
            }
            g_sprite_regs[REG_CONTROL] &= ~CTRL_DRAW_SPRITE;
        }
        
        if (data & CTRL_PRESENT) {
            /* ここまでに積まれた分を「1フレーム分」として確定する */
            g_uses_present = 1;
            if (g_draw_queue_count > 0) {
                memcpy(g_present_queue, g_draw_queue,
                       (size_t)g_draw_queue_count * sizeof(SpriteDrawQueue));
                g_present_count = g_draw_queue_count;
                sort_draw_queue(g_present_queue, g_present_count);
            } else {
                g_present_count = 0;
            }
            g_draw_queue_count = 0;
            g_sprite_regs[REG_CONTROL] &= ~CTRL_PRESENT;
        }

        if (data & CTRL_FLUSH_QUEUE) {
            SpriteDrawQueue *q;
            int i, n;

#ifdef NSPR_DEBUG_LOG
            {
                extern uint32_t HOGEvline;
                fprintf(stderr, "[NSPR] FLUSH vline=%u queue=%d present=%d\n",
                        HOGEvline, g_draw_queue_count, g_present_count);
            }
#endif
            if (g_uses_present) {
                /* 確定済みフレームを描く。クリアしないので、次の PRESENT が
                 * 来なければ同じ絵がそのまま保持される (黒落ちしない)。 */
                q = g_present_queue;
                n = g_present_count;
            } else {
                q = g_draw_queue;
                n = g_draw_queue_count;
                sort_draw_queue(q, n);
            }

            /* 奥（Z-order 小）から手前（Z-order 大）へ描画 */
            for (i = 0; i < n; i++) {
                int id = q[i].sprite_id;
                if (id < MAX_SPRITES && g_sprites[id])
                    NativeSprite_Draw(g_sprites[id], &q[i].params);
            }

            if (!g_uses_present)
                g_draw_queue_count = 0;
            g_sprite_regs[REG_CONTROL] &= ~CTRL_FLUSH_QUEUE;
        }

        if (data & CTRL_CLEAR_ALL) {
            /* 全スプライトクリア */
            NativeSpriteIO_Cleanup();
            NativeSpriteIO_Init();
            g_draw_queue_count = 0;
            g_present_count = 0;
            g_sprite_regs[REG_CONTROL] &= ~CTRL_CLEAR_ALL;
        }
    }
}

/* 描画キューをフラッシュ（外部から呼び出し可能） */
void NativeSpriteIO_FlushQueue(void)
{
    uint8_t control = g_sprite_regs[REG_CONTROL];
    g_sprite_regs[REG_CONTROL] = control | CTRL_FLUSH_QUEUE;
    NativeSpriteIO_Write(NATIVE_SPRITE_IO_BASE + REG_CONTROL, g_sprite_regs[REG_CONTROL]);
}

/* メモリマッピングテーブルに登録するための関数 */
uint8_t FASTCALL NativeSpriteIO_ReadWrapper(uint32_t adr)
{
    return NativeSpriteIO_Read(adr);
}

void FASTCALL NativeSpriteIO_WriteWrapper(uint32_t adr, uint8_t data)
{
    NativeSpriteIO_Write(adr, data);
}

#ifdef USE_NATIVE_SPRITE_IO
/* セーブ用: バッファにLEでuint16/32を書き、*p を進める */
static void nsprite_state_write_le16(uint8_t **p, uint16_t v)
{
    uint8_t *q = *p;
    q[0] = (uint8_t)(v & 0xff);
    q[1] = (uint8_t)(v >> 8);
    *p = q + 2;
}
static void nsprite_state_write_le32(uint8_t **p, uint32_t v)
{
    uint8_t *q = *p;
    q[0] = (uint8_t)(v & 0xff);
    q[1] = (uint8_t)((v >> 8) & 0xff);
    q[2] = (uint8_t)((v >> 16) & 0xff);
    q[3] = (uint8_t)(v >> 24);
    *p = q + 4;
}
static uint16_t nsprite_state_read_le16(const uint8_t **p)
{
    const uint8_t *q = *p;
    uint16_t v = (uint16_t)q[0] | ((uint16_t)q[1] << 8);
    *p = q + 2;
    return v;
}
static uint32_t nsprite_state_read_le32(const uint8_t **p)
{
    const uint8_t *q = *p;
    uint32_t v = (uint32_t)q[0] | ((uint32_t)q[1] << 8) | ((uint32_t)q[2] << 16) | ((uint32_t)q[3] << 24);
    *p = q + 4;
    return v;
}

/* セーブ前: g_sprites の内容を g_native_sprite_state_buf にエンコード */
static void NativeSpriteIO_EncodeStateBuffer(void)
{
    uint8_t *p = g_native_sprite_state_buf;
    uint32_t used = NATIVE_SPRITE_STATE_HEADER_SIZE;
    int i;

    for (i = 0; i < MAX_SPRITES; i++) {
        if (g_sprites[i] && g_sprites[i]->width > 0 && g_sprites[i]->height > 0) {
            uint32_t pixel_size = (uint32_t)g_sprites[i]->width * (uint32_t)g_sprites[i]->height * 2u;
            if (used + pixel_size > NATIVE_SPRITE_STATE_BUF_SIZE)
                pixel_size = NATIVE_SPRITE_STATE_BUF_SIZE - used;
            if (pixel_size > 0u)
                used += pixel_size;
        }
    }

    nsprite_state_write_le32(&p, used);
    for (i = 0; i < MAX_SPRITES; i++) {
        if (g_sprites[i] && g_sprites[i]->width > 0 && g_sprites[i]->height > 0) {
            uint32_t pixel_size = (uint32_t)g_sprites[i]->width * (uint32_t)g_sprites[i]->height * 2u;
            uint32_t remain = (uint32_t)(NATIVE_SPRITE_STATE_BUF_SIZE - (p - g_native_sprite_state_buf));
            if (pixel_size > remain)
                pixel_size = remain;
            *p++ = 1;
            nsprite_state_write_le16(&p, (uint16_t)g_sprites[i]->width);
            nsprite_state_write_le16(&p, (uint16_t)g_sprites[i]->height);
            nsprite_state_write_le16(&p, g_sprites[i]->transparent);
            nsprite_state_write_le32(&p, pixel_size);
            memcpy(p, g_sprites[i]->pixels, pixel_size);
            p += pixel_size;
        } else {
            *p++ = 0;
            nsprite_state_write_le16(&p, 0);
            nsprite_state_write_le16(&p, 0);
            nsprite_state_write_le16(&p, 0);
            nsprite_state_write_le32(&p, 0);
        }
    }
}

/* ロード後: g_native_sprite_state_buf から g_sprites を復元 */
static void NativeSpriteIO_DecodeStateBuffer(void)
{
    const uint8_t *p = g_native_sprite_state_buf;
    uint32_t used;
    int i;

    for (i = 0; i < MAX_SPRITES; i++) {
        if (g_sprites[i]) {
            NativeSprite_Destroy(g_sprites[i]);
            g_sprites[i] = NULL;
        }
    }

    used = nsprite_state_read_le32(&p);
    if (used < 4 + 11 || used > NATIVE_SPRITE_STATE_BUF_SIZE)
        return;

    for (i = 0; i < MAX_SPRITES; i++) {
        uint8_t exists = *p++;
        uint16_t w = nsprite_state_read_le16(&p);
        uint16_t h = nsprite_state_read_le16(&p);
        uint16_t trans = nsprite_state_read_le16(&p);
        uint32_t pixel_size = nsprite_state_read_le32(&p);

        if (exists && w > 0 && h <= 512 && pixel_size == (uint32_t)w * (uint32_t)h * 2u) {
            NativeSprite *s = NativeSprite_Create((int)w, (int)h);
            if (s && pixel_size <= (uint32_t)(NATIVE_SPRITE_STATE_BUF_SIZE - (p - g_native_sprite_state_buf))) {
                NativeSprite_SetTransparent(s, trans);
                memcpy(s->pixels, p, pixel_size);
                g_sprites[i] = s;
            } else if (s) {
                NativeSprite_Destroy(s);
            }
            p += pixel_size;
        }
    }
}

int NativeSpriteIO_StateAction(StateMem *sm, int load, int data_only)
{
    int ret;
    SFORMAT StateRegs[] = {
        SFARRAYN(g_sprite_regs, NATIVE_SPRITE_IO_SIZE, "NSpriteRegs"),
        SFVARN(g_active_sprite_id, "NSpriteActiveId"),
        SFVARN(g_draw_queue_count, "NSpriteQueueCnt"),
        SFARRAYN(g_draw_queue, (uint32_t)(MAX_SPRITES * sizeof(SpriteDrawQueue)), "NSpriteQueue"),
        SFARRAYN(g_native_sprite_state_buf, NATIVE_SPRITE_STATE_BUF_SIZE, "NSpriteData"),
        SFEND
    };

    if (!load)
        NativeSpriteIO_EncodeStateBuffer();

    ret = PX68KSS_StateAction(sm, load, data_only, StateRegs, "X68K_NSpriteIO", false);

    if (ret && load)
        NativeSpriteIO_DecodeStateBuffer();

    return ret;
}
#endif

