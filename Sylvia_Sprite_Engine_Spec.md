# ハードウェアスプライト描画エンジン「Sylvia」詳細仕様書
**Sylvia (Advanced Affine & Blending Sprite Engine) Specification**

[English version](Sylvia_Sprite_Engine_Spec.en.md)

- **ドキュメントバージョン**: 1.3.0 (2026-10-25)
- **対象プラットフォーム**: X68030 Serenity (Cyclone V / DE1-SoC) および `px68k-libretro`
- **参照元実装**: `px68k-libretro` ([native_sprite_io.c](px68k-libretro/x68k/native_sprite_io.c), [native_sprite.c](px68k-libretro/libretro/native_sprite.c), [native_sprite.h](px68k-libretro/libretro/native_sprite.h), [windraw.c](px68k-libretro/libretro/windraw.c))
- **コードネーム**: **Sylvia**（3D ポリゴンエンジン Olivia と対をなすスプライトエンジン）
- **上位仕様**: [X68030_Serenity_Spec.md](X68030_Serenity_Spec.md)

> [!NOTE] **この文書の読み方**
> 本書は `px68k-libretro` のネイティブスプライト拡張 (`0xEB7000`) の動作仕様、および X68030 Serenity におけるバンドレンダリング・256 スロット・可変サイズテクスチャ割り当ての設計仕様を記述しています。

---

## 1. 概要 (Overview)

### 1.1 Sylvia エンジンの位置づけ
「Sylvia」は、実機 X68000 の標準スプライト（16×16 ドット、16 色、最大 128 個、拡大縮小・回転なし）の限界を超えるために設計された、**拡大縮小・任意角回転・アルファブレンド対応のスプライトアクセラレータ**です。`px68k-libretro` のネイティブスプライト MMIO (`0xEB7000`) と同一のプログラミングモデルを提供します。

- **Sylvia (スプライトエンジン)**: 最大 256 スロットの RGB565 テクスチャ、アフィン変換（拡大・縮小・回転・反転）、4 種類のブレンドモード、Z-order ソート。描画先は**合成済みフレームバッファ (テキストを含む全レイヤーの最前面)**。
- **Olivia (3D ポリゴンエンジン、N3D 互換、`0xEB5000`)**: モデルを登録して描画リストで描く 3D エンジン。フレーム末に Sylvia より先 (奥) に描く。

```
+-------------------------------------------------------------------------------+
|                               X68030 Serenity                                 |
|                                                                               |
|  [Musashi MC68030 @ 仮想25MHz (ARM)]                                          |
|       |                                                                       |
|       +--- (MMIO 0xEB7000) ---> [ARM: Sylvia レジスタ解釈 / スロット管理]     |
|       |                              | テクスチャ (DDR3) / 記述子リスト        |
|       |                              v                                        |
|       |                         [FPGA: Sylvia バンドレンダラ]                  |
|       |                              | DDA サンプリング + α/加算/減算/乗算     |
|       +--- (MMIO 0xEB5000) ---> [Olivia] 3D ポリゴン (N3D)                    |
|       |                              |                                        |
|       +--- (0xC00000 GVRAM) --> [X68000 標準ビデオ] → キャプチャ               |
|                                      |                                        |
|                                      v                                        |
|                     [DDR3 フレームバッファ (トリプルバッファ)]                 |
|                                      |                                        |
|                                      v                                        |
|                           [スキャンアウト / スケーラ → VGA]                    |
+-------------------------------------------------------------------------------+
```

### 1.2 主要機能
1. **最大 256 スロットのスプライト管理** (px68k と同じ):
   - スプライト ID: `0` 〜 `255`。各スロットは最大 512×512 ドットの RGB565 テクスチャ。
   - 描画キューは **256 エントリ** (同一 ID を複数位置に描画可能)。
2. **アフィン変換**:
   - 拡大縮小: 固定小数点 8.8（`0x0001` = 1/256 倍 〜 `0xFFFF` ≒ 255.996 倍、`0x0000` は 1.0 倍扱い）。
   - 任意角回転: 16bit 角度（時計回り）。
   - 水平/垂直反転、任意の回転中心。
3. **カラーブレンディング**:
   - 16bit カラーキーによる透明色判定（`0x0000` もキーとして有効）。
   - 8bit マスターアルファ、4 種類の合成演算（通常α / 加算 / 減算 / 乗算）。
4. **Z-order ソート & フレーム確定 (`CTRL_PRESENT`)**:
   - Z 値 (0〜65535) の昇順に描画（大きい値ほど手前）。**同じ Z 値は登録順** (px68k のバブルソートは安定ソート)。
   - `CTRL_PRESENT` 使用時は確定済みキューが次の確定まで毎フレーム再描画され、ゲーム側のフレーム落ちで画面が黒落ちしません。

---

## 2. メモリマップ & MMIO レジスタ仕様 (Register Map)

### 2.1 アドレス割り当て

| アドレス範囲 | サイズ | 用途 | 説明 |
|---|---|---|---|
| `0x00EB7000 - 0x00EB7FFF` | 4KB | **Sylvia MMIO レジスタ** | 68k から見えるレジスタ。ARM 側エミュレータがバイト配列として保持・解釈 |
| `0x00000000 - 0x00BFFFFF` | 12MB | **メイン RAM** | スプライト元ピクセルデータ (Big-Endian RGB565) の配置先 |

### 2.2 MMIO レジスタ一覧 (ベースアドレス: `0xEB7000`)

> [!NOTE] **リセット値**
> px68k では初期化時および `CTRL_CLEAR_ALL` 実行時に **全レジスタが 0 にクリア**されます。本仕様も互換のため同じとします。特に `ALPHA = 0` は「完全透明 (非表示)」、`SCALE = 0` は「1.0 倍」として扱われるため、アプリケーションは描画ごとに全パラメータを設定してください (§5 のサンプルコード参照)。

| オフセット | レジスタ名 | サイズ | R/W | リセット値 | 機能概要 |
|---|---|---|---|---|---|
| `0x000` | `REG_CONTROL` | 8-bit | R/W | `0x00` | コマンド実行トリガー |
| `0x001` | *(予約)* | 8-bit | - | `0x00` | 未使用 |
| `0x002` | `REG_SPRITE_ID` | 8-bit | R/W | `0x00` | 操作対象スプライト番号 (**0 〜 255**) |
| `0x003` | *(予約)* | 8-bit | - | `0x00` | 未使用 |
| `0x004` | `REG_X_POS` | 16-bit | R/W | `0x0000` | 描画位置 X (符号付き 16-bit) |
| `0x006` | `REG_Y_POS` | 16-bit | R/W | `0x0000` | 描画位置 Y (符号付き 16-bit) |
| `0x008` | `REG_SCALE_X` | 16-bit | R/W | `0x0000` | X 拡大率 (8.8 固定小数点、0 は 1.0 扱い) |
| `0x00A` | `REG_SCALE_Y` | 16-bit | R/W | `0x0000` | Y 拡大率 (8.8 固定小数点、0 は 1.0 扱い) |
| `0x00C` | `REG_ANGLE` | 16-bit | R/W | `0x0000` | 回転角度 (時計回り) |
| `0x00E` | `REG_CENTER_X` | 16-bit | R/W | `0x0000` | スプライト内回転中心 X |
| `0x010` | `REG_CENTER_Y` | 16-bit | R/W | `0x0000` | スプライト内回転中心 Y |
| `0x012` | `REG_FLAGS` | 8-bit | R/W | `0x00` | bit0: flip_x, bit1: flip_y, bit2: enable |
| `0x013` | *(予約)* | 8-bit | - | `0x00` | 未使用 |
| `0x014` | `REG_ALPHA` | 8-bit | R/W | `0x00` | 不透明度 (`0` = 透明 〜 `255` = 不透明) |
| `0x015` | *(予約)* | 8-bit | - | `0x00` | 未使用 |
| `0x016` | `REG_COLOR_MOD` | 16-bit | R/W | `0x0000` | 予約 (px68k で未実装。値による色変化なし) |
| `0x018` | `REG_DATA_ADDR` | 24-bit | R/W | `0x000000` | テクスチャ元データのメイン RAM アドレス (3 バイト Big-Endian) |
| `0x01B` | *(予約)* | 8-bit | - | `0x00` | 未使用 |
| `0x01C` | `REG_DATA_WIDTH` | 16-bit | R/W | `0x0000` | テクスチャ幅 (1〜512) |
| `0x01E` | `REG_DATA_HEIGHT`| 16-bit | R/W | `0x0000` | テクスチャ高さ (1〜512) |
| `0x020` | `REG_TRANSPARENT`| 16-bit | R/W | `0x0000` | カラーキー透明色 (RGB565) |
| `0x022` | *(予約)* | 16-bit | - | `0x0000` | 未使用 |
| `0x024` | `REG_Z_ORDER` | 16-bit | R/W | `0x0000` | 表示優先順位 (**大きい値ほど前面**) |
| `0x026` | *(予約)* | 16-bit | - | `0x0000` | 未使用 |
| `0x028` | `REG_LAYER_PRI` | 8-bit | R/W | `0x00` | 予約 (px68k では保持のみ・描画に未使用) |
| `0x029` | *(予約)* | 8-bit | - | `0x00` | 未使用 |
| `0x02A` | `REG_BLEND_MODE` | 8-bit | R/W | `0x00` | 合成モード (0=通常, 1=加算, 2=減算, 3=乗算。範囲外は 0) |
| `0x02B` | *(予約)* | 8-bit | - | `0x00` | 未使用 |
| `0x02C` | `REG_STATUS` | 8-bit | R (専用) | `0x00` | bit0: 最後の CREATE が成功し、そのスロットが存在 (失敗した CREATE の後は 0), bit1: レンダラビジー (FPGA 拡張) |

> [!NOTE]
> レジスタは**スロットごとではなく 1 組のみ**です。`REG_DATA_WIDTH` 等を読み出しても「最後に書き込んだ値」が返るだけで、指定スロットのサイズは返りません。

---

### 2.3 各レジスタの詳細仕様

#### (1) `REG_CONTROL` (オフセット `0x000`, 8-bit, R/W)
書き込みにより処理が実行され、処理後に該当ビットはクリアされます。複数ビットを同時に立てた場合は **CREATE → DESTROY → UPDATE → DRAW → PRESENT → FLUSH → CLEAR_ALL** の順に処理されます (px68k 実装順)。

| ビット | ビット名 | 機能 | 説明 |
|---|---|---|---|
| **bit 0** | `CTRL_CREATE_SPRITE` (0x01) | 作成/リシェイプ | `DATA_WIDTH`×`DATA_HEIGHT` (各 1〜512) のスロットを確保し `TRANSPARENT` を設定。既存スロットでサイズが異なれば作り直す (同サイズなら維持)。範囲外サイズは無視 |
| **bit 1** | `CTRL_DESTROY_SPRITE` (0x02) | 削除 | スロットを解放 |
| **bit 2** | `CTRL_UPDATE_SPRITE` (0x04) | ピクセル転送 | `DATA_ADDR` (偶数アドレスで、データ全体 `幅 × 高さ × 2` バイトが `0xC00000` 未満に収まること) からスロットへ **その時点のデータをコピー** (以後 RAM を書き換えても反映されない)。`DATA_WIDTH/HEIGHT` がスロットと異なれば透明色を保ったままリシェイプしてから転送 |
| **bit 3** | `CTRL_DRAW_SPRITE` (0x08) | キュー追加 | 現在のパラメータをキューに追加 (`FLAGS.enable=0`、スロット未作成、キュー満杯 (256) のときは無視) |
| **bit 4** | `CTRL_CLEAR_ALL` (0x10) | 全クリア | 全スロット破棄、キューと確定キューをクリア、**全レジスタを 0 にリセット**、PRESENT 使用モードも解除 |
| **bit 5** | `CTRL_FLUSH_QUEUE` (0x20) | キュー描画 | キューを描画する。**通常はアプリから発行不要** (フレーム末に自動実行される。§2.4) |
| **bit 6** | `CTRL_PRESENT` (0x40) | フレーム確定 | 現在のキューを Z ソートして確定キューへ移し、キューを空にする。以後「PRESENT 使用モード」になる |
| bit 7 | Reserved | 予約 | 0 を書くこと |

#### (2) `REG_X_POS` / `REG_Y_POS` (オフセット `0x004`, `0x006`, 符号付き 16-bit Big-Endian)
**符号付き 16-bit 整数（-32768 〜 +32767）** です。画面外へのはみ出しはクリップされます。

> [!CAUTION] **座標原点（アンカーポイント）の定義**
> `X_POS/Y_POS` は「スプライトの中心」ではありません。ビットマップ上の `(CENTER_X, CENTER_Y)` が画面上の **`(X_POS + CENTER_X, Y_POS + CENTER_Y)`** に来ます。この定義は回転・拡縮・反転の有無に関わらず共通です。画面上の `(target_x, target_y)` を中心にする場合:
> ```c
> REG_X_POS = target_x - CENTER_X;
> REG_Y_POS = target_y - CENTER_Y;
> ```

#### (3) `REG_SCALE_X` / `REG_SCALE_Y` (オフセット `0x008`, `0x00A`)
固定小数点 8.8 形式。`0x0100` = 1.0、`0x0200` = 2.0、`0x0080` = 0.5。`0x0000` は 1.0 として扱われます。

#### (4) `REG_ANGLE` (オフセット `0x00C`)
- 時計回りを正 (画面座標は Y 下向き)。`0x4000` ≒ 90°、`0x8000` ≒ 180°、`0xC000` ≒ 270°。
- px68k は `angle × 2π / 65535` で換算するため `0xFFFF` = 360° (= 0°) です。ハードウェアは `angle × 2π / 65536` (1024 エントリ等の sin/cos LUT と補間) を用います。差は最大約 0.0055° で視認できません。

#### (5) `REG_CENTER_X` / `REG_CENTER_Y` (オフセット `0x00E`, `0x010`)
回転・拡縮の支点 (スプライトローカル座標、符号なし 16bit)。通常は `(width / 2, height / 2)`。

#### (6) `REG_FLAGS` (オフセット `0x012`)
- **bit 0 (`flip_x`)** / **bit 1 (`flip_y`)**: 反転。スプライト自身の座標系で中心を軸に反転してから、拡縮・回転します (§3.2 の $F_x, F_y$)。反転したスプライトも、反転していないものと同じ向きに回ります。
- **bit 2 (`enable`)**: `0` の場合 `CTRL_DRAW_SPRITE` は無視されます。

#### (7) `REG_ALPHA` (オフセット `0x014`)
- `0`: 完全透明 (描画結果は背景のまま) / `1`〜`254`: 半透明 / `255`: 完全不透明。

#### (8) `REG_DATA_ADDR` (オフセット `0x018`, 24-bit Big-Endian)
メイン RAM の実アドレス (`0x000000` 〜 `0xBFFFFF`)。奇数アドレス、またはデータ末尾 (`DATA_ADDR + 幅 × 高さ × 2`) が `0xC00000` を超える指定の UPDATE はピクセルを転送しません (スロットの内容は変わらない)。データは Big-Endian RGB565、行ピッチ = 幅 × 2 バイトです。

#### (9) `REG_TRANSPARENT` (オフセット `0x020`)
カラーキー (RGB565)。**CREATE 時にスロットへ記録**されます (UPDATE でのリシェイプ時は既存の透明色を維持)。一致したテクセルは描画されません。

#### (10) `REG_Z_ORDER` (オフセット `0x024`)
大きい値ほど手前。キューを昇順 (小→大) にソートして順に描画します。同値は登録順です。

> [!NOTE]
> `native_sprite_io.c` はキューを昇順に安定ソートし、順に上書きするので「大きい値が前面」です (`native_sprite.h` の構造体コメントもこれに合わせて修正済み)。

#### (11) `REG_BLEND_MODE` (オフセット `0x02A`)
背景ピクセル（$Dst$、合成済みフレームバッファの値）とスプライトピクセル（$Src$）を R/G/B 各チャンネル (R,B: 5bit, G: 6bit) で合成します。$Max$ は R,B = 31、G = 63。除算は整数の切り捨てです。

| 設定値 | モード名 | 数式 | 用途 |
|---|---|---|---|
| `0` | **通常 (Normal)** | $Out = \lfloor \frac{Src \cdot \alpha + Dst \cdot (255 - \alpha)}{255} \rfloor$ ($\alpha = 255$ なら $Src$) | 標準アルファブレンド |
| `1` | **加算 (Additive)** | $Tmp = \min(Src + Dst, Max)$, $Out = \lfloor \frac{Tmp \cdot \alpha + Dst \cdot (255 - \alpha)}{255} \rfloor$ | 爆発・ビーム等の発光表現 |
| `2` | **減算 (Subtractive)**| $Tmp = \max(Dst - Src, 0)$, 以下同上 | 影・暗がり |
| `3` | **乗算 (Multiply)** | $Tmp = \lfloor \frac{Src \cdot Dst}{Max} \rfloor$, 以下同上 | カラーフィルター |

- $\alpha = 0$ のピクセルは背景のまま (描画スキップと等価)。
- 「255 で割る」は FPGA では $(x \cdot 257 + 257) \gg 16$ 等の近似ではなく、**px68k と一致させる場合は定数除算器 (乗算 + 補正) で厳密に実装**します。

### 2.4 フレーム末の自動 flush と `CTRL_PRESENT`

px68k ではエミュレータのフレーム描画末尾 (`WinDraw_Draw()`) で自動的に `CTRL_FLUSH_QUEUE` が実行されます。初期のスプライトデモも `CTRL_FLUSH_QUEUE`/`CTRL_PRESENT` を明示発行せず、この自動 flush を利用できます。

| モード | フレーム末 (VBlank) の動作 |
|---|---|
| **PRESENT 未使用** (既定) | 現在のキューを Z ソートして描画し、キューを空にする |
| **PRESENT 使用** (一度でも `CTRL_PRESENT` を書いた後) | 確定キューを描画する (クリアしない。次の PRESENT まで同じ内容を毎フレーム描画) |

> [!WARNING] **px68k との意図的な差異**
> - アプリが**フレーム途中で明示的に `CTRL_FLUSH_QUEUE`** を発行した場合、px68k はその時点の `ScrBuf` に描画します (その後に描かれるラインのエミュレータ描画で一部上書きされ得る)。本ハードウェアでは、そのキュー内容を**そのフレームの末尾描画に繰り延べ**ます (常に最前面に表示される)。
> - PRESENT 使用モードで明示 FLUSH を発行すると px68k では確定キューが二重に描画されます (半透明が濃くなる) が、本ハードウェアでは無視します。

- **表示しないフレーム (フレームスキップ)**: px68k はフレーム末の描画自体を行いません。PRESENT 未使用モードでは、FLUSH と同じくキューを空にします (描かないだけ)。PRESENT 使用モードでは何もしません。溜めたままにすると、次に表示するフレームで古い位置のスプライトまで描かれ、256 件の上限で新しい描画が捨てられるためです。
- **前フレームの絵を残さない**: px68k はスプライトを合成済みフレームバッファ (`ScrBuf`) に直接描きます。エミュレータは変化のない行を描き直さないため、スプライトを描いた行は次のフレームで描き直す対象 (`TextDirtyLine`) にします。これにより残像や、半透明・加算の重ね掛け (毎フレーム濃くなる) が起きません。本ハードウェアは毎フレームのキャプチャ画像に描くので、この処理は不要です。
- **セーブステート**: レジスタ・キュー・確定キュー・PRESENT 使用モード・スロットの画素を保存します。画素は 2MB の固定領域に入る分だけ保存し、入りきらないスロットは寸法と透明色だけを保存して、ロード時に透明色で塗った空スロットとして作り直します。

---

## 3. アフィン変換アルゴリズム & 描画パス

### 3.1 描画パス (px68k 準拠)

```mermaid
flowchart TD
    Start["描画リクエスト"] --> C1{"回転 0・反転なし・alpha 255・BLEND 0 ?"}
    C1 -- Yes --> C2{"等倍 (Scale == 1.0) ?"}
    C2 -- Yes --> Fast["Fast パス: 等倍矩形コピー + カラーキー"]
    C2 -- No --> Scaled["Scaled パス: X/Y 独立 DDA 拡縮 + カラーキー"]
    C1 -- No --> Full["Full Affine パス: 逆行列 DDA サンプリング + ブレンダー"]
```

- Fast/Scaled パスの左上位置は `fast_x = X_POS + CENTER_X - (int)(CENTER_X × ScaleX)` (Y も同様) です。等倍なら `X_POS` そのものです。
- Scaled パスのテクスチャ増分は `(width << 16) / dst_width` (`dst_width = (int)(width × ScaleX)`) です。
- `COLOR_MOD` は未実装 (色は変化しない) なので、パスの選択には使いません。以前は `0xFFFF` 以外 (リセット値 0 を含む) だと見た目は同じまま Full パスに入っていました。ハードウェアもパス選択条件を px68k と同一にします (サンプリング位置の丸めが Fast/Scaled と Full でわずかに異なるため)。
- `ALPHA = 0` のスプライトは描画しません (完全透明。背景のまま)。

### 3.2 逆アフィン変換と DDA

順方向変換行列 $M$ ($F_x, F_y = \pm 1$ は反転):

$$M = R(\theta) \cdot S \cdot F = \begin{pmatrix} \cos\theta \cdot S_x F_x & -\sin\theta \cdot S_y F_y \\ \sin\theta \cdot S_x F_x & \cos\theta \cdot S_y F_y \end{pmatrix}$$

反転 ($F$) と拡縮 ($S$) はスプライトの座標系で先にかけ、そのあと回転 ($R$) します。X/Y で倍率が違っても、回転したときにスプライトがせん断されません。

$\det M = S_x S_y F_x F_y$ より逆変換行列 $M^{-1} = F^{-1} S^{-1} R(-\theta)$ は:

$$M^{-1} = \begin{pmatrix} A & B \\ C & D \end{pmatrix} = \begin{pmatrix} \frac{\cos\theta}{S_x} F_x & \frac{\sin\theta}{S_x} F_x \\ -\frac{\sin\theta}{S_y} F_y & \frac{\cos\theta}{S_y} F_y \end{pmatrix}$$

テクスチャ座標:

$$U = A \cdot (X_{scr} - X_{pos} - C_x) + B \cdot (Y_{scr} - Y_{pos} - C_y) + C_x$$
$$V = C \cdot (X_{scr} - X_{pos} - C_x) + D \cdot (Y_{scr} - Y_{pos} - C_y) + C_y$$

- **描画範囲**: テクスチャ 4 隅を $M$ で変換したバウンディングボックス (最小側は `floor`、最大側は `ceil` で外側へ丸め、max を含む) を画面でクリップした矩形。範囲内で $(U, V)$ がテクスチャ外のピクセルは描画しません。
- **丸め規則**: $(U, V)$ の整数化は **`floor`** です ($-1 < U < 0$ はテクスチャ外)。以前の実装は 0 方向への切り捨て (C の `(int)`) だったため、テクスチャの左端・上端だけ 1 テクセル太って見えていました。サンプリング位置は画素の左上 (整数座標) で、Fast パスと一致します。
- 逆行列は $\det M = 0$ (または非有限) のときだけ描画しません (倍率は 1/256 以上なので通常は起きない)。
- **DDA**: X 方向に 1 進むごとに $U \mathrel{+}= A,\ V \mathrel{+}= C$。各ライン先頭値は $U_0 + B \cdot row$ を 1 回の乗算で求め、DDA の誤差蓄積を 1 ライン内 (最大 768 ステップ) に限定します。固定小数点は符号付き 16.16 形式 (誤差は 768 ステップで約 0.006 テクセル)。

> [!TIP] **行列計算は ARM 側で行う**
> $A, B, C, D$・初期値・バウンディングボックスはスプライトごとに 1 回だけ必要な値なので、ARM が px68k と同じ float 演算 (`cosf/sinf`) で計算し、固定小数点化して記述子に格納します。FPGA には sin/cos LUT や除算器が不要になり、px68k との一致性も高まります。

---

## 4. FPGA ハードウェア回路アーキテクチャ (Hardware Architecture)

### 4.1 ARM と FPGA の分担

| 処理 | 担当 | 内容 |
|---|---|---|
| MMIO レジスタ (`0xEB7000`) の保持・コマンド解釈 | ARM | px68k の [native_sprite_io.c](px68k-libretro/x68k/native_sprite_io.c) と同等のロジック |
| スロット管理 (CREATE/DESTROY/リシェイプ) | ARM | DDR3 のテクスチャプールから、**スロットごとに実サイズ (幅 × 高さ × 2 バイト) で割り当てる** (§4.1.1) |
| ピクセル転送 (UPDATE) | ARM | メイン RAM (DDR3) → テクスチャ領域へコピー (+ キャッシュフラッシュ) |
| キュー / 確定キュー / 安定 Z ソート | ARM | 最大 256 エントリ |
| 行列・バウンディングボックス計算、記述子リスト生成 | ARM | VBlank 開始時に DDR3 上へ書き出し、FPGA をキック |
| バンドレンダリング (DDA サンプリング / カラーキー / ブレンド) | **FPGA** | 本章で定義 |

### 4.1.1 テクスチャプールの割り当て (サイズ可変)

px68k はスロットを作るとき、`malloc(幅 × 高さ × 2)` で実サイズだけ確保し、確保できなければスロットを作りません ([native_sprite.c](px68k-libretro/libretro/native_sprite.c))。Sylvia も同じくサイズ可変で割り当てます。

| 項目 | 仕様 |
| :--- | :--- |
| プール | DDR3 の予約領域 (`reserved-memory`)。大きさは設定で決める (既定 32MB)。全 256 スロットを最大サイズ 512×512 で埋めても足りる 128MB にすれば、確保に失敗することはなくなる |
| 割り当ての単位 | 幅 × 高さ × 2 バイトを 64 バイト単位に切り上げる (DDR3 のバースト読み出しに合わせる)。行のピッチは px68k と同じく 幅 × 2 バイト |
| 割り当ての方式 | ARM のソフトウェアで、空き領域リストから割り当てる (ベストフィットなど)。CREATE で新規確保、サイズが変わるリシェイプ (CREATE / UPDATE) は解放してから確保し直す (px68k の Destroy → Create と同じ) |
| 解放のタイミング | DESTROY やリシェイプで解放した領域は、**FPGA がその領域を読んでいる可能性がある間は再利用しない**。描画中のフレーム (`STATUS.BUSY` = 1) が終わってから空き領域に戻す |
| 断片化への対処 | 空きの合計は足りているのに連続した領域が取れない場合は、FPGA が描画していない間に、使用中のテクスチャを詰め直して (移動して) から確保し直す。記述子は毎フレーム ARM がスロット表から作り直すので、移動しても FPGA 側の変更はいらない |
| 確保に失敗した場合 | 詰め直しても足りなければ、px68k の `malloc` 失敗と同じくスロットを作らない。`REG_STATUS` bit0 (最後の CREATE が成功し、そのスロットが存在) が 0 になる ([native_sprite_io.c](px68k-libretro/x68k/native_sprite_io.c)) |
| FPGA から見たもの | 記述子の `tex_base` (テクスチャ先頭の DDR3 アドレス) と `tex_w` / `tex_h` だけ。割り当て方式は FPGA の回路に影響しない |

プールの既定値 32MB は仮の値です。Phase 2 の ARM ソフト描画でスプライト技術デモなどの実使用量を記録し、決め直します。

### 4.2 記述子フォーマット (64 バイト/エントリ, 案)

| フィールド | ビット幅 | 内容 |
|---|---|---|
| `tex_base` | 32 | テクスチャ先頭 (DDR3 物理アドレス) |
| `tex_w`, `tex_h` | 16 × 2 | テクスチャ寸法 (行のピッチは `tex_w` × 2 バイト) |
| `transparent` | 16 | カラーキー |
| `alpha`, `blend`, `path` | 8 + 2 + 2 | α、ブレンドモード、描画パス (Fast/Scaled/Full) |
| `bbox_x0, bbox_y0, bbox_x1, bbox_y1` | 16 × 4 | クリップ済み描画矩形 |
| `u0, v0` | 32 × 2 | 矩形左上での $(U, V)$ (16.16) |
| `A, B, C, D` | 32 × 4 | 逆行列 (16.16) |

### 4.3 ブロック構成

```
+---------------------------------------------------------------------------------------+
| Cyclone V FPGA (Sylvia Band Renderer)                                                 |
|                                                                                       |
|   [CSR (LW H2F)] DESC_BASE / DESC_COUNT / FB_BASE / FB_PITCH / START / STATUS         |
|          |                                                                            |
|          v                                                                            |
|   +-------------------+      +---------------------+      +-----------------------+   |
|   | Descriptor Fetch  | ---> | Band Binner         | ---> | Affine DDA Core       |   |
|   | (F2SDRAM 読み出し) |      | (bbox とバンドの交差) |      | (U,V 生成 / 範囲判定) |   |
|   +-------------------+      +---------------------+      +-----------------------+   |
|                                                                       |               |
|                                                                       v               |
|   +-------------------+      +---------------------+      +-----------------------+   |
|   | Texture Fetch     | ---> | Texture Cache       | ---> | ColorKey & Blender    |   |
|   | (F2SDRAM, 8x8 tile)|     | (16〜32KB M10K)     |      | (α/加算/減算/乗算)    |   |
|   +-------------------+      +---------------------+      +-----------------------+   |
|                                                                       |               |
|                                                                       v               |
|   +------------------------------------------------+                                  |
|   | Band Buffer (ping-pong 2 x 768 x 16 line x 16bit) | <== FB 読み込み / 書き戻し    |
|   +------------------------------------------------+         (F2SDRAM, シーケンシャル) |
+---------------------------------------------------------------------------------------+
```

### 4.4 動作シーケンス
1. VBlank 開始時、ARM が記述子リスト (Z 昇順) を DDR3 に書き、`START` をキック。`STATUS.BUSY` = 1。Sylvia は、そのフレームのキャプチャ画像に Olivia (N3D) を描き終えたバンドから描画を始めます (上位仕様 §4.4。バンド処理を Olivia と共通にする案は Olivia 仕様 §14.2)。
2. 画面を上から 16 ライン単位のバンドに分割。バンド $k$ を FB からバンドバッファへ読み込む (同時に前バンドを書き戻す: ピンポン)。
3. 記述子を順に走査し、bbox がバンドと交差するものについて、交差ラインごとに bbox の X 範囲を DDA で走査、テクセル取得 → カラーキー → ブレンド → バンドバッファ更新。
4. 全バンド完了で `STATUS.BUSY` = 0、`DONE` 割り込み/フラグ。この FB を表示キューへ渡します。
5. 次の VBlank までに完了しなかった場合は `OVERRUN` を立て、表示は前フレームの完成 FB を継続します。

### 4.5 性能見積もり
- 動作クロック 100MHz、キャッシュヒット時 1 ピクセル/クロック。キャッシュミス・バンド入出力を含めた平均を 0.5 ピクセル/クロックと見積もると、1 フレーム (約 18ms) で約 90 万ピクセル。
- 768×512 画面 (39.3 万ピクセル) の約 2.3 面分の bbox 面積を描画可能。全画面クリア用スプライト 1 枚 + 中小スプライト数十枚のシーンでも予算内に収まる見込みです (Phase 2 の ARM ソフト描画で bbox 面積を実測して確認)。
- バンド入出力の DDR3 帯域: 768×512×2 バイト × 2 (読み + 書き) × 55.5Hz ≒ 87MB/s。テクスチャ読み出しを加えても DDR3 (理論 3.2GB/s) に対して十分小さい値です。

### 4.6 リソース見積もり (Cyclone V 5CSEMA5F31C6)

| ユニット | ALMs | M10K | DSP | 備考 |
|---|---|---|---|---|
| CSR / 記述子フェッチ / バンドビナー | ~800 | 4 | 0 | 記述子 FIFO |
| アフィン DDA コア | ~1,000 | 0 | 2〜4 | ライン先頭の乗算 + 加算器 |
| テクスチャフェッチ & キャッシュ | ~1,200 | 14〜28 | 0 | 16〜32KB |
| カラーキー & ブレンダー | ~900 | 0 | 6 | R/G/B 乗算 + 255 定数除算 |
| バンドバッファ (ピンポン) | ~300 | 40 | 0 | 768×16×16bit×2 (8 ライン化で 20) |
| F2SDRAM インターフェース / アービタ | ~800 | 4 | 0 | |
| **合計** | **~5,000** | **62〜76** | **8〜10** | ALM 約 16%、M10K 約 16〜19% |

---

## 5. プログラミングガイド (C言語サンプル)

`px68k-libretro` のネイティブスプライト (`0xEB7000`) と互換の制御コード例です。

```c
#include <stdint.h>

#define SYLVIA_BASE          0xEB7000
#define SYLVIA_REG_U8(off)   (*(volatile uint8_t  *)(SYLVIA_BASE + (off)))
#define SYLVIA_REG_U16(off)  (*(volatile uint16_t *)(SYLVIA_BASE + (off)))

/* コマンドビット */
#define CTRL_CREATE_SPRITE   0x01
#define CTRL_DESTROY_SPRITE  0x02
#define CTRL_UPDATE_SPRITE   0x04
#define CTRL_DRAW_SPRITE     0x08
#define CTRL_CLEAR_ALL       0x10
#define CTRL_FLUSH_QUEUE     0x20
#define CTRL_PRESENT         0x40

/* 1. スプライトの登録・ピクセル転送 */
void sylvia_init_sprite(int id, int w, int h, uint16_t transparent, const void *pixel_data)
{
    uint32_t addr = (uint32_t)pixel_data;          /* 0xC00000 未満であること */

    SYLVIA_REG_U8(0x002)  = (uint8_t)id;
    SYLVIA_REG_U16(0x01C) = (uint16_t)w;            /* 1〜512 */
    SYLVIA_REG_U16(0x01E) = (uint16_t)h;            /* 1〜512 */
    SYLVIA_REG_U16(0x020) = transparent;            /* CREATE 時に記録される */
    SYLVIA_REG_U8(0x000)  = CTRL_CREATE_SPRITE;

    SYLVIA_REG_U8(0x018)  = (uint8_t)(addr >> 16);
    SYLVIA_REG_U8(0x019)  = (uint8_t)(addr >> 8);
    SYLVIA_REG_U8(0x01A)  = (uint8_t)(addr & 0xFF);
    SYLVIA_REG_U8(0x000)  = CTRL_UPDATE_SPRITE;     /* この時点のデータがコピーされる */
}

/* 2. 中心アンカー指定によるスプライト描画登録
 *    w, h はそのスロットのテクスチャ寸法 (レジスタは 1 組しかないため、
 *    呼び出し側で管理した値を渡す。REG_DATA_WIDTH を読み戻してはいけない) */
void sylvia_draw_sprite(int id, int w, int h, int center_x_scr, int center_y_scr,
                        int scale_8_8, uint16_t angle, int z_order,
                        int alpha, int blend_mode, int flip_x)
{
    int half_w = w / 2;
    int half_h = h / 2;

    SYLVIA_REG_U8(0x002)  = (uint8_t)id;

    /* 画面上の中心に配置するため、位置 = 中心 - 回転支点 */
    SYLVIA_REG_U16(0x004) = (uint16_t)(center_x_scr - half_w);
    SYLVIA_REG_U16(0x006) = (uint16_t)(center_y_scr - half_h);

    SYLVIA_REG_U16(0x008) = (uint16_t)scale_8_8;
    SYLVIA_REG_U16(0x00A) = (uint16_t)scale_8_8;
    SYLVIA_REG_U16(0x00C) = angle;
    SYLVIA_REG_U16(0x00E) = (uint16_t)half_w;
    SYLVIA_REG_U16(0x010) = (uint16_t)half_h;
    SYLVIA_REG_U8(0x014)  = (uint8_t)alpha;         /* リセット値 0 = 非表示なので必ず設定 */
    SYLVIA_REG_U16(0x016) = 0xFFFF;                 /* COLOR_MOD: 予約 (未実装)。0xFFFF を推奨 */
    SYLVIA_REG_U16(0x024) = (uint16_t)z_order;
    SYLVIA_REG_U8(0x028)  = 0;                      /* LAYER_PRI: 予約 */
    SYLVIA_REG_U8(0x02A)  = (uint8_t)blend_mode;

    /* フラグ: 描画有効 + 反転 */
    SYLVIA_REG_U8(0x012)  = 0x04 | (flip_x ? 0x01 : 0x00);

    /* キューに追加 */
    SYLVIA_REG_U8(0x000)  = CTRL_DRAW_SPRITE;
}

/* 3. フレーム完了時の確定 (任意。使う場合は毎フレーム末に呼ぶ)
 *    呼ばない場合は、フレーム末 (VBlank) にその時点のキューが自動描画・クリアされる */
void sylvia_end_frame(void)
{
    SYLVIA_REG_U8(0x000)  = CTRL_PRESENT;
}
```

---

## 6. まとめ

1. **px68k 互換のプログラミングモデル**:
   - レジスタの意味・リセット値・コマンド処理順・アンカー座標・安定 Z ソート・ブレンド式を px68k 実装に合わせて定義しました。意図的な差異は §2.4 の 2 点のみです。
2. **実現可能なハードウェア構成**:
   - テクスチャとフレームバッファを DDR3 に置き、バンドレンダリングで背景アクセスをシーケンシャル化することで、FPGA 側 SDRAM の帯域とオンチップメモリ容量の制約を回避します。
   - 行列計算を ARM に任せ、FPGA は DDA + ブレンドに専念させることで回路規模を約 5,000 ALM に抑えます。
3. **Olivia との統合**:
   - フレーム末に「キャプチャ画像 → Olivia (N3D)」の順に描いた画面の上 (最前面) へ、Sylvia が描画します。

---

## 7. 付録: 関連ソースコード・ドキュメントリンク一覧

### 7.1 Sylvia (スプライト) 関連ソース
* MMIO レジスタ I/O ハンドラ: [px68k-libretro/x68k/native_sprite_io.c](px68k-libretro/x68k/native_sprite_io.c)
* アフィン変換・ブレンダー描画本体: [px68k-libretro/libretro/native_sprite.c](px68k-libretro/libretro/native_sprite.c)
* ヘッダ・データ構造体定義: [px68k-libretro/libretro/native_sprite.h](px68k-libretro/libretro/native_sprite.h)
* フレーム末自動 flush: [px68k-libretro/libretro/windraw.c](px68k-libretro/libretro/windraw.c)
* MMIO アドレスフック: [px68k-libretro/x68k/bg.c](px68k-libretro/x68k/bg.c)

### 7.2 システム統合仕様書
* X68030 Serenity 全体仕様書: [X68030_Serenity_Spec.md](X68030_Serenity_Spec.md)
* 3D ポリゴンエンジン (N3D 互換) 詳細仕様書: [Olivia_Polygon_Engine_Spec.md](Olivia_Polygon_Engine_Spec.md)
