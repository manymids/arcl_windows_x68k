# X68030 Serenity 詳細仕様書
## (ARM Musashi 68030 エミュレーション ＋ FPGA ビデオ/サウンド & 拡張描画エンジン)

[English version](X68030_Serenity_Spec.en.md)

- **プロジェクト名**: **X68030 Serenity**（セレニティ）
- **文書バージョン**: 2.0.0 (2026-10-25)
- **ターゲットハードウェア**: Terasic DE1-SoC (Cyclone V SX SoC **5CSEMA5F31C6**: 32,070 ALM / M10K 397 個 (3,970 Kbit) / DSP 87 個 / HPS: Cortex-A9 Dual 800MHz + DDR3 1GB / FPGA 側 SDRAM 64MB 16bit)
- **参照実装**: `px68k-libretro` のネイティブスプライト (`0xEB7000`) とネイティブ 3D (N3D、`0xEB5000`)
- **個別詳細仕様書**:
  - スプライトエンジン: [Sylvia_Sprite_Engine_Spec.md](Sylvia_Sprite_Engine_Spec.md)
  - ネイティブ 3D エンジン (N3D 互換): [Olivia_Polygon_Engine_Spec.md](Olivia_Polygon_Engine_Spec.md)

> [!NOTE] **この文書の読み方**
> 本書は現在の仕様を記述しています。「(案)」「(推定)」「要実測」と付けた記述はハードウェア実装前の見積もりまたは設計案です。

---

## 1. システム概要とアーキテクチャ全体像

X68030 Serenity は、**X68030 (MC68030 25MHz) 相当**の動作をベースに、`px68k-libretro` で実装された **「拡大縮小・回転対応ネイティブスプライト (Sylvia)」** と **「ネイティブ 3D (N3D) = Olivia」** を ARM と FPGA で実現するハイブリッド・レトロワークステーションです。

### 1.1 役割分担（ヘテロジニアス・コンピューティング）

CPU に密結合でタイミングがソフトウェア側で決まるデバイスは ARM 側、映像・音声の実時間生成やピクセル単位の大量処理を伴うものは FPGA 側に配置します。

```mermaid
flowchart TB
    subgraph HPS ["ARM HPS (Cortex-A9 x2, 800MHz)"]
        CPU["Musashi MC68030 (仮想 25MHz)"]
        ARMDEV["ARM 側エミュレーションデバイス: MFP / DMAC / FDC / SCSI / RTC / SRAM / SCC / IOI / システムポート"]
        NEXT["拡張 MMIO エミュレーション: 0xEB5000 Olivia (N3D, ジオメトリ処理) / 0xEB7000 Sylvia"]
        DDR3["DDR3 1GB: メイン RAM 12MB / Olivia 多角形リスト / Sylvia テクスチャプール / フレームバッファ / GVRAM・TVRAM シャドウ"]
    end

    LW["LW H2F ブリッジ (32bit): レジスタ・コマンド"]
    H2F["H2F ブリッジ: GVRAM/TVRAM/PCG 書き込み (ポステッド)"]
    F2S["F2SDRAM ポート: FPGA から DDR3 へのアクセス"]

    subgraph FPGA ["FPGA (Cyclone V 32k ALM)"]
        subgraph STD ["標準 X68000 ビデオ/サウンド"]
            CRTC["CRTC / ビデオコントローラ / 標準スプライト・BG"]
            VRAM["GVRAM 512KB / TVRAM 512KB / PCG (FPGA 側 SDRAM 64MB)"]
            SND["YM2151 (OPM) / MSM6258 (ADPCM)"]
        end
        subgraph EXT ["拡張描画エンジン"]
            CAP["映像キャプチャ (ネイティブ走査 → DDR3 FB)"]
            OLV["Olivia (N3D): ポリゴンラスタライザ"]
            SYL["Sylvia: スプライト・バンドレンダラ"]
            SCL["フレーム合成 / スキャンアウト / スケーラ → VGA"]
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

| 側 | 担当デバイス | 配置理由 |
| :--- | :--- | :--- |
| **ARM (ソフトウェア)** | MC68030 (Musashi)、MFP (MC68901)、DMAC (HD63450)、FDC、SCSI (MB89352)、RTC、SRAM、SCC (マウス)、I/O コントローラ、拡張 MMIO (Sylvia/Olivia のレジスタ解釈とコマンド投入) | CPU 命令実行と同期して動く・メイン RAM (DDR3) を直接扱う・ディスクイメージ (.HDS/.XDF) を Linux ファイルとして扱う |
| **FPGA (ハードウェア)** | CRTC、ビデオコントローラ (パレット/プライオリティ)、標準スプライト/BG、TVRAM/PCG、OPM、ADPCM、映像キャプチャ/フレーム合成/スケーラ、Sylvia、**Olivia (N3D のラスタライザ、案)** | ドット単位の実時間処理・ピクセル単位の大量処理・大きなメモリ帯域が必要 |

#### 拡張描画の機能境界

| 機能 | 担当 | 備考 |
| :--- | :--- | :--- |
| ゲームロジック / 描画リストの組み立て | CPU (MC68030) | アプリケーションのソフトウェア |
| **3D 描画** (モデル変換・クリップ・陰影・ラスタライズ) | **Olivia (N3D)**: ジオメトリは ARM、ラスタライズは FPGA (案) | CPU は RAM 上のモデル・描画リストのアドレスを渡すだけ |
| スプライト (拡縮・回転・ブレンド) | FPGA (Sylvia) | 行列計算・Z ソートは ARM |
| CPU との連携 | ARM → FPGA | 68k は RAM 上の配列 (モデル・描画リスト・スプライト画像) のアドレスを MMIO に渡し、ARM が解釈して FPGA へ渡す |

> [!NOTE]
> DMAC はメイン RAM (ARM 側 DDR3) と ADPCM/FDC/SCSI 間の転送を行うため ARM 側に置きます。ADPCM へのデータ供給は ARM から FPGA 内 FIFO へのポステッド書き込みで行います (約 15.6kHz/2 バイトレートであり帯域上問題なし)。

### 1.2 HPS-FPGA 間インターフェース

| インターフェース | 用途 | 備考 |
| :--- | :--- | :--- |
| **Lightweight HPS-to-FPGA (32bit)** | CRTC/VC/OPM/ADPCM レジスタ、Sylvia/Olivia の内部 CSR | ARM 物理アドレス `0xFF200000-0xFF3FFFFF` (2MB)。68k アドレスとは別空間 |
| **HPS-to-FPGA (32/64/128bit)** | GVRAM/TVRAM/PCG への書き込み | ARM 物理アドレス `0xC0000000-`。書き込みはポステッド (CPU はほぼ待たない) |
| **FPGA-to-SDRAM (F2SDRAM)** | フレームバッファ、Olivia 多角形リスト、Sylvia テクスチャ・記述子 | Linux の `reserved-memory` で DDR3 領域を確保。ARM からは Normal Non-cacheable でマップ |
| **FPGA-to-HPS 割り込み (任意)** | VSYNC/ラスタ割り込み通知 | 本仕様では原則ポーリング (§5 課題⑥参照) |

---

## 2. メモリマップとアドレス空間 (68030 から見た空間)

X68030 の 24bit 領域 (`0x000000-0xFFFFFF`) のマッピングです。68k から見たアドレスはすべて Musashi のメモリハンドラで解釈され、「担当側」に振り分けられます。

| アドレス範囲 | サイズ | 対象機能 | 担当側 | 備考 |
| :--- | :--- | :--- | :--- | :--- |
| `0x000000 - 0xBFFFFF` | 12 MB | **メイン RAM** | ARM (DDR3, キャッシュ有効) | ARM ローカルアクセス (最速パス)。Olivia (N3D) のモデル・描画リストは ARM がここから直接読む |
| `0xC00000 - 0xDFFFFF` | 2 MB 空間 (実体 512KB) | **グラフィック VRAM (GVRAM)** | FPGA (SDRAM) + ARM シャドウ | 16色: 4 ページ×512KB 空間、256色: 2 ページ、65536色: `0xC00000-0xC7FFFF` |
| `0xE00000 - 0xE7FFFF` | 512 KB | **テキスト VRAM (TVRAM)** | FPGA (SDRAM) + ARM シャドウ | 128KB × 4 プレーン。BRAM 実装は容量的に不可 |
| `0xE80000 - 0xE81FFF` | 8 KB | CRTC | FPGA | テキストのラスタコピー・グラフィック高速クリアは FPGA 側で VRAM を書き換える (ARM がシャドウにも同じ処理を適用) |
| `0xE82000 - 0xE83FFF` | 8 KB | ビデオコントローラ (パレット `0xE82000-`) | FPGA | |
| `0xE84000 - 0xE85FFF` | 8 KB | DMAC (HD63450) | ARM | |
| `0xE86000 - 0xE87FFF` | 8 KB | エリアセット | ARM | |
| `0xE88000 - 0xE89FFF` | 8 KB | MFP (MC68901) | ARM | VDISP/HSYNC/CIRQ/OPM IRQ は FPGA ステータスをポーリング |
| `0xE8A000 - 0xE8BFFF` | 8 KB | RTC (RP5C15) | ARM | |
| `0xE8C000 - 0xE8FFFF` | 16 KB | プリンタ / システムポート | ARM | |
| `0xE90000 - 0xE91FFF` | 8 KB | OPM (YM2151) | FPGA | |
| `0xE92000 - 0xE93FFF` | 8 KB | ADPCM (MSM6258V) | FPGA | |
| `0xE94000 - 0xE95FFF` | 8 KB | FDC | ARM | .XDF/.DIM イメージ |
| `0xE96000 - 0xE97FFF` | 8 KB | HDD I/F (**内蔵 SCSI: `0xE96020-0xE9603F`**) | ARM | X68030 内蔵 SCSI (MB89352)。.HDS イメージ |
| `0xE98000 - 0xE9FFFF` | 32 KB | SCC / PPI (ジョイスティック) / I/O コントローラ | ARM | |
| `0xEA0000 - 0xEAFFFF` | 64 KB | 拡張 I/O (外付け SCSI ボード等) | — | 本仕様では未使用 |
| `0xEB0000 - 0xEB07FF` | 2 KB | 標準スプライト / BG レジスタ | FPGA | |
| `0xEB5000 - 0xEB5FFF` | 4 KB | **【拡張】ネイティブ 3D (Olivia)** | ARM で解釈・ジオメトリ処理 → FPGA でラスタライズ (案) | `px68k-libretro` 拡張 (N3D) |
| `0xEB6000 - 0xEB6FFF` | 4 KB | (未使用) | — | ネイティブ Grp 領域。Serenity では実装しない |
| `0xEB7000 - 0xEB7FFF` | 4 KB | **【拡張】ネイティブ Sprite (Sylvia)** | ARM で解釈 → FPGA | `px68k-libretro` 拡張 |
| `0xEB8000 - 0xEBFFFF` | 32 KB | PCG / BG データ | FPGA | |
| `0xED0000 - 0xED3FFF` | 16 KB | SRAM (バッテリーバックアップ) | ARM | ファイルに永続化 |
| `0xF00000 - 0xFBFFFF` | 768 KB | CGROM | ARM + FPGA | テキスト表示用フォントは FPGA 側にも必要に応じ配置 |
| `0xFC0000 - 0xFDFFFF` | 128 KB | 内蔵 SCSI IPL ROM (`ROM30.DAT`) | ARM | |
| `0xFE0000 - 0xFFFFFF` | 128 KB | IPL ROM (`IPLROM30.DAT`) | ARM | |

> [!WARNING] **拡張 MMIO 領域の互換性**
> `0xEB5000/0xEB7000` は実機ではスプライトコントローラ領域 (`0xEB0000-0xEB7FFF`) 内の未使用部分です。エミュレータ独自拡張であり、実機ソフトがこの領域を触る可能性は低いもののゼロではありません。ARM 側で拡張の有効/無効を切り替えられるようにします。
> `0x01000000` 以上の領域の応答 (バスエラー/ミラー/ハイメモリ) は実機 X68030 の挙動に合わせて Musashi 側で実装します。

---

## 3. CPU サブシステム仕様 (ARM HPS 側)

* **エミュレータコア**: `Musashi` (68030 モード、PMMU 対応版)
  * Musashi の PMMU/FPU 実装は部分的です。MC68882 (X68030 のオプション FPU) を使うソフトの互換性は別途検証が必要です。命令/データキャッシュ (各 256 バイト) のタイミングはモデル化されません。
* **実行環境**: Linux (CPU1 を `isolcpus` で専有し `SCHED_FIFO` で実行) を基本とし、遅延要件を満たせない場合は CPU1 をベアメタル (AMP) 化します。
* **速度同期 (仮想 25MHz)**:
  * Musashi の消費サイクル数を積算する**仮想クロック**を持ち、FPGA の走査線カウンタ (HSYNC) と **1 走査線 (31kHz で約 32µs) 単位**で突き合わせてスロットリングします。命令単位で実時間 25MHz に厳密同期させることは不可能かつ不要です。
  * MC68030 のバスサイクルは最小 2 クロック (同期, STERM) / 3 クロック (非同期, DSACK) です (68000 の 4 クロックとは異なります)。メイン RAM アクセスのウェイトは X68030 実機値をサイクル加算で模擬します。
* **FPGA 側デバイスへのアクセス**:
  * 物理バスの DTACK/DSACK ハンドシェイクは存在しません。ARM が LW ブリッジを読み出す間、ARM コア自体がストールします (数百 ns〜1µs 程度。Phase 0 で実測)。
* **VRAM はシャドウ方式 (GVRAM / TVRAM)**: 本体は FPGA 側 SDRAM にあり、ARM 側 DDR3 に読み出し用のシャドウを持ちます。
  * **読み出し**: シャドウから返します。シャドウは ARM の通常のメモリ (キャッシュ有効) なので、メイン RAM と同程度の速さで読めます。
  * **書き込み**: シャドウを更新し、同じ値を H2F ブリッジへポステッド書き込みして FPGA の SDRAM に反映します (CPU はほぼ待たない)。
  * **FPGA 側が VRAM を書き換える操作** (CRTC のテキストラスタコピー、グラフィック高速クリア) は、ARM 側でも同じ処理をシャドウに適用します。どちらも範囲とプレーンを指定したコピー / クリアなので、ARM 側の実装は単純です。
* **SCSI ブート環境**:
  * `px68k-libretro` で実績のある SCSI `.HDS` イメージマウントロジック ([spc030.c](px68k-libretro/x68k/spc030.c)) を ARM 側に統合し、`IPLROM30.DAT` + `ROM30.DAT` からの SCSI ブートをサポートします。

---

## 4. 拡張グラフィック回路仕様 (FPGA 側)

`px68k-libretro` の [native_sprite_io.c](px68k-libretro/x68k/native_sprite_io.c) (Sylvia) と [native_3d_io.c](px68k-libretro/x68k/native_3d_io.c) (Olivia) を基準とし、**68k から見えるレジスタの意味は `px68k-libretro` と同一**です。レジスタ解釈は ARM 側エミュレータが行い、描画処理を FPGA に委譲します。

### 4.1 拡張スプライトエンジン "Sylvia" MMIO レジスタマップ (`0xEB7000 - 0xEB7FFF`)

> [!NOTE] **スプライトスロット数 (256 個、px68k と同じ)**
> スロットは **256 (ID 0〜255)**、描画キューは **256 エントリ**です ([native_sprite_io.c](px68k-libretro/x68k/native_sprite_io.c) の `MAX_SPRITES 256`)。
> スロット管理は ARM が行い、FPGA は描画記述子だけを処理するため、スロット数は FPGA の回路に影響しません。テクスチャは px68k と同じく実サイズ (幅 × 高さ × 2 バイト) で、DDR3 のテクスチャプールから割り当てます (Sylvia 仕様 §4.1.1)。

| オフセット | サイズ | レジスタ名 | 機能・仕様 |
| :--- | :--- | :--- | :--- |
| `0x000` | 8bit | **CONTROL** | bit0: 作成, bit1: 削除, bit2: データ更新, bit3: 描画キュー追加, bit4: 全クリア, bit5: キュー flush, bit6: フレーム確定 (CTRL_PRESENT)。複数ビット同時指定時は 作成→削除→更新→描画→確定→flush→全クリア の順に処理 |
| `0x002` | 8bit | **SPRITE_ID** | スプライト番号 (0〜255) |
| `0x004` | 16bit | **X_POS** | 符号付き 16bit。ビットマップ上の `(CENTER_X, CENTER_Y)` が画面 `(X_POS+CENTER_X, Y_POS+CENTER_Y)` に来る位置 |
| `0x006` | 16bit | **Y_POS** | 同上 |
| `0x008` | 16bit | **SCALE_X** | 固定小数点 8.8 (`0x0100` = 1.0)。`0x0000` は 1.0 として扱う |
| `0x00A` | 16bit | **SCALE_Y** | 同上 |
| `0x00C` | 16bit | **ANGLE** | 時計回り。px68k は `angle × 2π / 65535` (`0xFFFF` = 360°)。ARM が px68k と同じ float 演算で行列を計算する |
| `0x00E` | 16bit | **CENTER_X** | 回転・拡縮中心 X (スプライト内ローカル座標) |
| `0x010` | 16bit | **CENTER_Y** | 同上 Y |
| `0x012` | 8bit | **FLAGS** | bit0: X 反転, bit1: Y 反転, bit2: 描画有効 (0 だと DRAW を無視) |
| `0x014` | 8bit | **ALPHA** | 0 = 完全透明 〜 255 = 完全不透明 (**リセット値 0 = 非表示** に注意) |
| `0x016` | 16bit | **COLOR_MOD** | 予約 (px68k で未実装。`0xFFFF` 以外でも色は変化しない) |
| `0x018` | 24bit | **DATA_ADDR** | テクスチャ元データのメイン RAM アドレス (`< 0xC00000` のみ有効、Big-Endian RGB565 配列) |
| `0x01C` | 16bit | **DATA_WIDTH** | 幅 1〜512 |
| `0x01E` | 16bit | **DATA_HEIGHT**| 高さ 1〜512 |
| `0x020` | 16bit | **TRANSPARENT**| 透明色カラーキー (RGB565、`0x0000` もキーとして有効)。CREATE 時にスロットへ設定 |
| `0x024` | 16bit | **Z_ORDER** | 大きい値が手前 (昇順に描画、同値は登録順) |
| `0x028` | 8bit | **LAYER_PRI** | 予約 (px68k では保持のみで未使用) |
| `0x02A` | 8bit | **BLEND_MODE** | `0`: 通常α, `1`: 加算, `2`: 減算, `3`: 乗算 |
| `0x02C` | 8bit | **STATUS** | 読取専用。bit0: 最後に CREATE したスロットが存在, bit1: Sylvia 描画中 (FPGA 拡張) |

> [!NOTE] **アンカー座標系**
> 画面上の中心座標 `(x, y)` に配置する場合は `X_POS = x - CENTER_X`, `Y_POS = y - CENTER_Y` と指定します。詳細は [Sylvia_Sprite_Engine_Spec.md](Sylvia_Sprite_Engine_Spec.md) を参照。

### 4.2 アフィン逆変換 ("Sylvia" コア)

px68k の順方向行列は $M = \begin{pmatrix} \cos\theta \cdot S_x \cdot F_x & -\sin\theta \cdot S_x \cdot F_x \\ \sin\theta \cdot S_y \cdot F_y & \cos\theta \cdot S_y \cdot F_y \end{pmatrix}$ ($F_x, F_y = \pm 1$ は反転) です。$\det M = S_x S_y F_x F_y$ より、逆行列は次の通りです (反転なしの場合)。

$$\begin{pmatrix} U \\ V \end{pmatrix} = \begin{pmatrix} \frac{\cos\theta}{S_x} & \frac{\sin\theta}{S_y} \\ -\frac{\sin\theta}{S_x} & \frac{\cos\theta}{S_y} \end{pmatrix} \begin{pmatrix} X_{scr} - X_{pos} - C_x \\ Y_{scr} - Y_{pos} - C_y \end{pmatrix} + \begin{pmatrix} C_x \\ C_y \end{pmatrix}$$

反転ありの場合は第 1 列に $F_x$、第 2 列に $F_y$ を乗じます。行列 4 要素 (A, B, C, D) はスプライトごとに 1 回だけ **ARM が計算**して記述子に格納し、FPGA は走査中に**加算のみ (DDA)** で $(U, V)$ を更新します (X 方向 +1 で $U \mathrel{+}= A, V \mathrel{+}= C$。各ライン先頭値は $U_0 + B \cdot row$ を 1 回の乗算で求める)。

### 4.3 ネイティブ 3D エンジン "Olivia" (N3D 互換、`0xEB5000 - 0xEB5FFF`)

Olivia は `px68k-libretro` の **N3D (ネイティブ 3D 拡張)** と同じプログラミングモデルを提供します。68k から見える動作 (レジスタ・コマンド・データ形式・フレームの扱い) は N3D と同一とし、詳細は [Olivia_Polygon_Engine_Spec.md](Olivia_Polygon_Engine_Spec.md) の第 1 部に、根拠のコード箇所付きでまとめています。

- **方式**: 68k はモデル (頂点・面) を登録し、毎フレーム「モデル番号 + 回転・位置・スケール」の描画アイテム配列を RAM に置いて、そのアドレスを 1 回書くだけです。行列演算・変換・クリップ・カリング・陰影・ラスタライズはすべてエンジン側で行います。三角形を 1 個ずつレジスタに書く方式ではありません。
- **主なコマンド**: `MODEL_UPLOAD`、`MAT_TRS` / `MAT_LOOKAT` / `MAT_MUL` / `MAT_SET_VIEW`、`SET_PROJECTION` / `SET_LIGHT` / `SET_FOG`、`DRAW_LIST` / `DRAW_MODEL` / `DRAW_PRIMS` (画面座標の HUD など)、`XFORM_POINTS` (点列を画面座標に変換して RAM に返す)、`CLEAR` / `PRESENT`。
- **描画内容**: 凸多角形のフラットシェーディング (平行光源 + 環境光)、面単位のフォグ、16bit Z バッファ、ニア面クリップ、裏面カリング、通常 α / 加算合成、ワイヤーフレーム。
- **描画先**: GVRAM ではなくフレームバッファ。フレーム末に「X68000 画面 → Olivia → Sylvia」の順に描きます。
- **上限**: 1 フレーム 2048 多角形、モデル 128 体、1 モデル 1024 頂点 / 1024 面、行列 16 スロット。

**Serenity での分担 (方針は決定、最終形は未決)**: できるだけ FPGA に寄せる。Phase 2 ではすべて ARM で動かし (案 B) 基準画像を作る。Phase 3 でラスタライズ・Z・合成を FPGA に移す (案 A: ジオメトリは ARM)。Phase 1 の合成結果で回路に余裕があれば、ジオメトリも FPGA に移す (案 C)。どの案でも、68k の MMIO の受け取りとメイン RAM の受け渡しは ARM に残る。案の比較は Olivia 仕様の第 2 部を参照してください。

### 4.4 映像パイプラインとレイヤー合成

px68k は N3D とネイティブスプライトを**エミュレータの合成済みフレームバッファ (`ScrBuf`) に直接描画**します。フレーム末の順序は「エミュレータの画面 → N3D (Olivia) → ネイティブスプライト (Sylvia)」です ([windraw.c](px68k-libretro/libretro/windraw.c))。Serenity はこの順序をそのまま再現します。

```mermaid
flowchart LR
    NAT["X68000 ネイティブ映像 (CRTC タイミング, 15/24/31kHz): Text / Grp(GVRAM) / BG / 標準スプライトを実機プライオリティで合成"]
    CAP["キャプチャ: ライン単位で DDR3 FB(N) へ書き込み"]
    OLV["Olivia (N3D): 確定済みフレームの多角形を描画矩形に描く (CLEAR で矩形内を塗る)"]
    SYL["Sylvia: 確定キューを FB(N) に Z 昇順で描画 (α/加算/減算/乗算)"]
    OUT["スキャンアウト / スケーラ: 完成した FB を VGA 31kHz で出力"]
    NAT --> CAP --> OLV --> SYL --> OUT
```

- **レイヤー順序**: X68000 標準レイヤー (テキスト/グラフィック/BG/スプライト) は実機のプライオリティレジスタに従ってネイティブ映像段で合成されます。その上に **Olivia (N3D)**、最前面に **Sylvia** が描画されます。
- **Olivia の描画矩形**: Olivia の `CLEAR` は描画矩形の内側を単色で塗るため、矩形内の X68000 画面は隠れます (N3D と同じ)。
- **ブレンド**: Olivia と Sylvia の合成は、FB 上の実際の背景ピクセルに対して行うため、px68k と同じ結果になります。
- **トリプルバッファ**: キャプチャ中 / 描画中 / 表示中 の 3 面を DDR3 上でローテーションします。表示遅延は約 1〜2 フレームです。
- **ダイレクト出力モード**: Phase 1 やレイテンシ重視時のため、ネイティブ映像を DDR3 フレームバッファを経由せず直接 VGA に出すバイパス経路を残します (この場合 Olivia・Sylvia は無効。15kHz モードは 15kHz 対応モニタが必要)。
- `LAYER_PRI` によるスプライトの奥/手前振り分けは px68k 未実装のため予約とします。

---

## 5. 【重要】FPGA で実現が難しい点・課題と解決策

> [!WARNING] **実装上のボトルネック**
> ソフトウェア実装 (px68k) をハイブリッド構成に落とし込む際の物理的制約と、その解決策を以下に定義します。

### 課題 ①: スプライトテクスチャの格納場所とメモリ帯域
* **問題点**:
  * px68k のスプライトは最大 512×512 ドット × 16bit。256 スロットを最大サイズで埋めると 128MB です (実際は実サイズで割り当てるのでずっと小さい)。一般的なスプライトデモでもスロットごとの実データ合計は約 0.5〜0.9MB あり、**オンチップ M10K 全量 (約 496KB) を超えます**。
  * したがって「表示中の各ラインでテクスチャを毎ピクセルランダム読み出しする」スキャンライン方式は、テクスチャを SDRAM/DDR3 に置く限り 1 ピクセル/クロックを維持できません。
* **解決策 (DDR3 フレームバッファ + バンドレンダリング)**:
  * テクスチャは **HPS DDR3 (帯域 理論 3.2GB/s)** の予約領域に置きます。CREATE/DESTROY/UPDATE は ARM ソフトウェアがテクスチャ領域を管理・コピーします。
  * Sylvia はフレーム末に確定キューを受け取り、画面を **16 ライン単位のバンド**に分割して、バンドをオンチップに読み込み → そのバンドに掛かるスプライトを Z 昇順で描画 → 書き戻し、を繰り返します。
  * 描画予算は 1 フレーム (約 18ms)。100MHz・平均 0.5 ピクセル/クロックで約 90 万ピクセル (768×512 画面の約 2.3 面分) を描画できます。時間内に終わらない場合は前フレームを再表示します (STATUS で検出可能)。

### 課題 ②: 逆アフィン変換の除算 (Sylvia)
* **問題点**: ピクセルごとの除算は FPGA リソースと Fmax を大きく損ないます。
* **解決策 (DDA)**: 逆行列の 4 要素 $A = \frac{\cos\theta}{S_x}F_x,\ B = \frac{\sin\theta}{S_y}F_y,\ C = -\frac{\sin\theta}{S_x}F_x,\ D = \frac{\cos\theta}{S_y}F_y$ を**スプライトごとに 1 回** ARM が計算します。走査中は X 方向に $(\Delta U, \Delta V) = (A, C)$ を加算するだけです。

### 課題 ③: テクスチャ読み出しの局所性 (Sylvia)
* **問題点**: 回転スプライトはテクスチャを斜めに読むため、DDR3 のバースト効率が下がります。
* **解決策**: 8×8 テクセルのタイル単位で読み込む 16〜32KB のテクスチャキャッシュ (M10K) を設けます。等倍・拡縮のみのスプライトは行方向の連続読み出しで済みます。

### 課題 ④: GVRAM への CPU 書き込みと表示読み出しの競合
* **問題点**: CPU 書き込み (H2F 経由) と CRTC の表示読み出しが SDRAM 上で競合します。
* **解決策**: 表示用 GVRAM は**次ラインを表示中に先読み**してオンチップのラインバッファ (ダブルバッファ) に保持します (水平帰線期間だけで 1 ライン 512 ワードを読み切ることは時間的に困難)。SDRAM アービタは 表示読み出し > CPU 書き込み (FIFO で吸収) の優先度とし、競合は FIFO による平滑化で吸収します。既存の FPGA-X68k (DE0-CV 版) の SDRAM 経路をそのまま使えます。

### 課題 ⑤: CPU-FPGA 間アクセス遅延
* **問題点**: Musashi から FPGA 側レジスタ/VRAM を**読む**たびに ARM コアがストールします (数百 ns〜1µs 程度)。実機 68030 の I/O アクセス (120ns〜数百 ns) より遅く、VRAM 読み出しを多用するソフトで速度低下します。
* **解決策**: GVRAM・TVRAM は ARM 側シャドウから読む (§3)。書き込みはポステッドで待たない。ステータス類 (VDISP/HSYNC/割り込み要因/Olivia・Sylvia の BUSY) は FPGA が 1 ワードにまとめ、ARM は走査線ごとに 1 回だけ読んで ARM 側にキャッシュする。

### 課題 ⑥: 割り込み・タイミング同期
* **問題点**: X68000 は VDISP・ラスタ割り込み (CRTC CIRQ)・MFP タイマで画面と同期するソフトが多く、31kHz では走査線間隔が約 32µs です。Linux の割り込み応答 (数十 µs) では追従できません。
* **解決策**: CPU1 専有 + ポーリングで、仮想クロックが 1 走査線分進むごとに FPGA の走査線カウンタ/イベントレジスタを読み、MFP (ARM 側) に VDISP/HSYNC/CIRQ を入力します。仮想時間と実時間のずれは最大 1〜2 走査線に収まるよう制御します。

### 課題 ⑦: キャッシュコヒーレンシ
* **問題点**: ARM が書いたテクスチャや記述子、68k のメイン RAM は L1/L2 キャッシュ上にあり、F2SDRAM 経由の FPGA 読み出しからは見えません。
* **解決策**:
  * FB は Non-cacheable でマップします。GVRAM・TVRAM のシャドウは ARM 専用なのでキャッシュを有効にできます。
  * Sylvia のテクスチャ・記述子は、FPGA へのキック前に ARM が明示的にキャッシュをクリーンします。
  * Olivia (N3D) のモデル・描画リストは ARM が読み、ARM が書いた多角形リストは FPGA へのキック前にキャッシュをクリーンします (案)。

### 課題 ⑧: FPGA リソース
* **実績値**: 既存の FPGA-X68k (DE0-CV 版, TG68 CPU・ディスクエミュレータ含む) は **16,837 ALM / M10K 264 個** (DE0-CV 5CEBA4F23C7 で 91% / 86%) を使用しています。
* **見積もり (DE1-SoC)**:

| ブロック | ALM | M10K | 備考 |
| :--- | :--- | :--- | :--- |
| 標準 X68000 ビデオ/サウンド (CPU・MFP・DMAC・FDC・ディスクエミュ等を除く) | 9,000〜14,000 | 150〜230 | 要合成確認 |
| HPS ブリッジ / SDRAM アービタ (GVRAM/TVRAM/PCG) / F2SDRAM | 1,000〜1,500 | 5〜10 | |
| 映像キャプチャ / フレーム合成 / スキャンアウト / スケーラ | 2,000〜3,000 | 20〜40 | |
| Sylvia (バンドレンダラ) | 4,000〜6,000 | 50〜70 | [詳細](Sylvia_Sprite_Engine_Spec.md) |
| Olivia (N3D ラスタライザ、案 A) | 2,500〜3,500 | 11〜24 | [詳細](Olivia_Polygon_Engine_Spec.md) §14.5。未検証の見積もり |
| **合計** | **18,500〜28,000 (58〜87%)** | **236〜374 (59〜94%)** | **M10K は上限側で余裕がない** |

* **対策**: CPU・ディスクエミュレータ等 ARM へ移すブロックを確実に削除する、Sylvia のバンド高さ (16→8 ライン) やテクスチャキャッシュ容量で M10K を調整する、Olivia の Z バッファを Sylvia と同じバンド単位にして描画矩形の幅に合わせる。

---

## 6. 実装フェーズ（ロードマップ）

| フェーズ | 開発内容 | 達成基準 |
| :--- | :--- | :--- |
| **Phase 0** | **基盤検証**: GHRD + Linux 起動、LW/H2F ブリッジ遅延の実測、DDR3 予約領域 + F2SDRAM、DDR3 フレームバッファから VGA 出力、H2F ブリッジへの連続書き込み (VRAM 書き込み) の速度の実測 | ブリッジ・DDR3 の読み書き遅延の実測値取得。DDR3 上のテストパターンが VGA に表示されること |
| **Phase 1** | **Musashi 68030 + FPGA ビデオ/サウンド結合**: CRTC/VC/TVRAM/標準スプライト/OPM/ADPCM を FPGA、GVRAM/TVRAM は SDRAM + ARM シャドウ、MFP/DMAC/FDC/SCSI/RTC/SRAM を ARM | Human68k が SCSI (.HDS) からブートし、ダイレクト出力モードで VGA 表示 (グラフィック画面を含む)・FM 音源が鳴ること |
| **Phase 2** | **キャプチャ → DDR3 FB → スケーラ & 参照実装**: **Olivia は `px68k-libretro` の N3D ([native_3d_io.c](px68k-libretro/x68k/native_3d_io.c) / [native_3d.c](px68k-libretro/libretro/native_3d.c)) を ARM でそのまま動かす (案 B)**。Sylvia も ARM ソフトウェア描画 ([native_sprite.c](px68k-libretro/libretro/native_sprite.c) を流用) で先行動作 | 3D シューティングデモとスプライト技術デモが ARM ソフト描画で正しく表示され、基準画像が得られること |
| **Phase 3** | **Olivia と Sylvia のハードウェア化**: Olivia (N3D の多角形ラスタライザ・Z・合成を FPGA へ。ジオメトリは ARM に残す: 案 A)、Sylvia (バンドレンダラ・DDA アフィン変換・テクスチャキャッシュ・4 種ブレンド) | それぞれ Phase 2 の基準画像とピクセル一致すること (Sylvia は丸め差を除く) |
| **Phase 4** | **統合・性能確認**。回路に余裕があれば Olivia のジオメトリも FPGA へ (案 C) | スプライト技術デモと 3D シューティングデモが表示フレームレート (31kHz モード約 55.5Hz) でフレーム落ちなく動作し、描画予算超過時の挙動が仕様通りであること |

---

### 付録: 関連ソースコード・ドキュメントリンク一覧

#### 1. 3D 描画エンジン「Olivia」(N3D) 関連
* MMIO / コマンド処理: [px68k-libretro/x68k/native_3d_io.c](px68k-libretro/x68k/native_3d_io.c)
* ジオメトリ / ラスタライザ: [px68k-libretro/libretro/native_3d.c](px68k-libretro/libretro/native_3d.c) / [px68k-libretro/libretro/native_3d.h](px68k-libretro/libretro/native_3d.h)
* MCP L3 診断ツール (`x68k_n3d`): [windows/arcl_l3.c](windows/arcl_l3.c)
* Olivia 単体詳細仕様書: [Olivia_Polygon_Engine_Spec.md](Olivia_Polygon_Engine_Spec.md)

#### 2. スプライトエンジン「Sylvia」関連
* MMIO レジスタ I/O ハンドラ: [px68k-libretro/x68k/native_sprite_io.c](px68k-libretro/x68k/native_sprite_io.c)
* アフィン変換・ブレンダー描画本体: [px68k-libretro/libretro/native_sprite.c](px68k-libretro/libretro/native_sprite.c)
* ヘッダ・データ構造体定義: [px68k-libretro/libretro/native_sprite.h](px68k-libretro/libretro/native_sprite.h)
* Sylvia 単体詳細仕様書: [Sylvia_Sprite_Engine_Spec.md](Sylvia_Sprite_Engine_Spec.md)

#### 3. エミュレータコア連携 & メモリ・ビデオ統合部
* MMIO バスフック (`0xEB5000` / `0xEB7000`): [px68k-libretro/x68k/bg.c](px68k-libretro/x68k/bg.c)
* GVRAM 実装・メモリアクセスルーチン: [px68k-libretro/x68k/gvram.c](px68k-libretro/x68k/gvram.c)
* パレットテーブル・パレットレジスタ: [px68k-libretro/x68k/palette.c](px68k-libretro/x68k/palette.c)
* フレームバッファ合成・フレーム末 flush (N3D → ネイティブスプライトの順): [px68k-libretro/libretro/windraw.c](px68k-libretro/libretro/windraw.c)
* X68030 内蔵 SCSI (MB89352) エミュレーション: [px68k-libretro/x68k/spc030.c](px68k-libretro/x68k/spc030.c)
