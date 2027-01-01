# X68030 Serenity Windows向けエミュレータ / MCPサーバ

[English version](README.en.md)

本プロジェクトは [px68k-libretro](https://github.com/libretro/px68k-libretro) をベースに、Windows 上で動作する Sharp X68000 エミュレータ用フロントエンドを提供します。
通常の SDL2 GUI による対話操作に加え、[Model Context Protocol (MCP)](https://modelcontextprotocol.io/) の stdio サーバーとして起動できます。MCP 対応クライアントから、画面取得、入力、Human68k コンソール、デバッグ情報およびセーブステートを操作できます。

本リポジトリには、BIOS、CG-ROM、Human68k、ゲームその他のディスクイメージは一切含まれません。利用者自身が適法に取得・保有するファイルを使用してください。

## 対象環境

- Windows 10 または Windows 11（64-bit）
- MSYS2 の `MINGW64` 環境（ソースからビルドする場合）
- X68000 実機由来の BIOS/CG-ROM ダンプ
- 起動するディスクイメージ（`.XDF`、`.HDF`、`.D88` または `.DIM`）

このフロントエンドは Windows / MinGW-w64 向けです。他の OS 向けのビルド手順は提供していません。

## 事前に用意するファイル

### BIOS / CG-ROM

X68000 の BIOS と CG-ROM は Sharp の著作物です。実機など、利用する権利のある環境から取得した次のファイルを用意してください。

```text
px68k/
  system/
    keropi/
      iplrom.dat
      cgrom.dat
      iplrom30.dat   (X68030 モード使用時)
      rom30.dat      (X68030 モード使用時・推奨)
```

上記のディレクトリは Git では管理されないため、新規 clone 後は必要に応じて作成してください。

PowerShell では、次のように作成できます。

```powershell
New-Item -ItemType Directory -Force px68k\system\keropi
```

BIOS / CG-ROM、Human68k システムディスク、ゲームディスクを本リポジトリへ commit・再配布しないでください。

### ディスクイメージ

起動したいディスクイメージを任意の場所に配置します。以下では `C:\X68000\HUMAN302.XDF` を例として使用します。パスに空白が含まれる場合は、コマンドラインまたは MCP 設定で適切に引数として指定してください。

## ビルド

1. [MSYS2](https://www.msys2.org/) を導入します。
2. 「MSYS2 MINGW64」シェルを開きます。`MSYSTEM=MINGW64` であることを確認してください。
3. ビルド依存パッケージを導入します。

```bash
pacman -S --needed mingw-w64-x86_64-toolchain mingw-w64-x86_64-SDL2 mingw-w64-x86_64-cmake
```

4. リポジトリのルートで CMake を構成・ビルドします。

```bash
cmake -S windows -B windows/build -G "MinGW Makefiles" -DCMAKE_BUILD_TYPE=Release
cmake --build windows/build -j
```

成功すると `windows/build/arcl_windows_x68k.exe` が生成されます。SDL2 と zlib は静的リンクされる構成のため、生成された実行ファイルには通常、別途 SDL2 DLL や zlib DLL を同梱する必要はありません。

`-DCMAKE_BUILD_TYPE=Release` は必ず付けてください。最適化なしのビルドは実機の半分以下の速度でしか動きません（省略時も Release になります）。

ファイル名やフォルダー名に日本語を使うには Windows 10 1903 以降が必要です。

ビルド設定を最初から作り直したい場合は `windows/build/` を削除してから、上記の `cmake -S` を再実行してください。

## 通常モードで起動する

次のコマンドで SDL2 ウィンドウを開き、指定したディスクイメージを起動します。

```powershell
windows\build\arcl_windows_x68k.exe --system-dir px68k\system C:\X68000\HUMAN302.XDF
```

通常モードでは、GUI のイベント処理・描画・エミュレーションを同一スレッドで処理します。実行速度はホスト性能に依存し、実機相当の速度に固定されません。

| キー | 操作 |
|---|---|
| `Esc` | 終了 |
| `F5` | 一時停止 / 再開 |
| `F1` | ウィンドウタイトルにフレーム番号・状態を表示 / 非表示 |
| `F2` | 現在の画面を PNG ファイルとして保存 |

CPU クロック、RAM 容量、CPU モード（68000 / 68030 / 68040）、および 030 拡張メモリは次のように指定できます。

```powershell
windows\build\arcl_windows_x68k.exe --system-dir px68k\system --clock 25 --ram 8 C:\X68000\HUMAN302.XDF
windows\build\arcl_windows_x68k.exe --system-dir px68k\system --cpu 68030 --ext-mem C:\X68000\HUMAN302.XDF
```

- `--clock`: `10`、`16`、`25`、`33`、`66`、`100` MHz（既定値: `10`）
- `--ram`: `1`〜`12` MB（既定値: `2`）
- `--cpu`: `68000`（既定値、C68K）、`68030` または `68040`（Musashi + 68881/68882 FPU / X68030 ハードウェアモード）
- `--ext-mem`: X68030 モードで `$01000000` からの 16MB 拡張 RAM（IO DATA TS-6BE16 相当）を有効化（`--cpu 68030` 時は既定で有効、`--no-ext-mem` で無効化、`--ext-mem-experimental` で最大 256MB）

### 拡張ハードウェア・ネイティブ拡張機能

- **Mercury Unit (M288 / MU4 / DMAC CH2)**: `$ECC000 - $ECC1FF` にマップされる Mercury-Unit（YMF288 デュアル搭載・16bit DAC・MU4 4ch PCM ストリームエンジン・DMAC CH2 連係）に対応しています。
- **Sylvia (Native Sprite I/O)**: `$EB7000 - $EB7FFF` にマップされるホスト側ネイティブスプライト拡張に対応しています（詳細仕様: [Sylvia_Sprite_Engine_Spec.md](Sylvia_Sprite_Engine_Spec.md)）。
- **Olivia (Native 3D / N3D I/O)**: `$EB5000 - $EB5FFF` にマップされるホスト側ネイティブ 3D ラスタライザ拡張に対応しており、MCP の L3 ツール `x68k_n3d` からポリゴン・ピクセル描画統計やカメラ・モデル状態を観測できます（詳細仕様: [Olivia_Polygon_Engine_Spec.md](Olivia_Polygon_Engine_Spec.md)）。
- **X68030 Serenity システム仕様**: 68030 + Sylvia + Olivia の統合アーキテクチャ仕様は [X68030_Serenity_Spec.md](X68030_Serenity_Spec.md) を参照してください。

## MCP モードで起動する

MCP モードでは、実行ファイルが標準入力・標準出力で改行区切りの JSON-RPC 2.0 を処理します。標準出力は MCP プロトコル専用のため、端末上で直接操作する用途には向きません。MCP クライアントから stdio サーバーとして起動してください。

```powershell
windows\build\arcl_windows_x68k.exe --mcp --mcp-layers all --system-dir px68k\system --arcl-allow-root C:\X68000 C:\X68000\HUMAN302.XDF
```

| オプション | 意味 |
|---|---|
| `--mcp-layers LIST` | 提供するレイヤー（`l0`〜`l4` のカンマ区切りか `all`。`control` は常に有効で、書いてもよい）。省略時は `l0,l1` |
| `--arcl-state-dir DIR` | `arcl_save_state` の名前付きスロットを置くフォルダ。省略時は実行ファイルと同じ場所の `arcl-state` |
| `--arcl-allow-root DIR` | MCP からホストのファイルを読み書きしてよいフォルダ（複数指定可）。`arcl_host_dir`、`arcl_mount`、各 tool の `path` はこの中だけ。相対パスは最初のフォルダから。指定しなければホストのファイルには触れません |

MCP モードでも既定では SDL2 ウィンドウを表示します。AI に操作を任せながら画面を確認でき、`F5` により GUI 側から一時停止・再開できます。GUI ウィンドウを表示せずにバックグラウンド（ヘッドレス）で実行したい場合は `--no-window` オプションを指定してください。起動直後のエミュレータは停止状態です。クライアントから `arcl_run` または `arcl_resume` を呼び出すまで、エミュレーションは進みません。

### MCP クライアントの設定

`.mcp.json.example` と `.codex/config.toml.example` は、パスを含まない設定例です。使用するクライアントに合わせてコピーし、ディスクイメージのプレースホルダーを実際のパスに変更してください。

```powershell
Copy-Item .mcp.json.example .mcp.json
```

`.mcp.json` および `.codex/config.toml` はローカル環境固有の設定として Git 管理対象外です。実行ファイルや BIOS、ディスクイメージと同様に公開リポジトリへ追加しないでください。

### レイヤー指定

`--mcp-layers` には `l0`〜`l4` のカンマ区切り、または `all` を指定します。省略時は `l0,l1` です。

| レイヤー | 主な機能 |
|---|---|
| Control | 実行、一時停止、リセット、セーブ / ロード |
| L0 | 画面取得、キーボード、マウス、ジョイパッド、音声キャプチャ |
| L1 | Human68k コンソール、ディスク交換、ホストディレクトリ |
| L2 | レジスタ、メモリ、ブレークポイント、逆アセンブル |
| L3 | 映像、VRAM、パレット、スプライト、DMA、割り込み、OPM、N3D (`x68k_n3d`) |
| L4 | 名前付きスナップショット、巻き戻し、実行速度計測 |

各 tool の正確な入力・出力形式は、MCP 接続後の `tools/list` が返す JSON Schema を参照してください。L2 以降にはエミュレート中の状態を書き換える機能が含まれるため、信頼できる MCP クライアントだけに接続してください。

### ARCL 共通仕様 v0.6

このサーバーは `arcl_common_spec.md` 12 章（統合プロファイル、v0.6）に合わせています。`arcl_status` は `arcl_spec: "0.6"` を返します。主な約束は次のとおりです。

- 返事: 成功は JSON テキストと `structuredContent`（同じ内容）。失敗は `isError: true` と `{"error": {"code", "message"}, ...}`。どちらにも `machine` `frame` `state` `running` が付きます。code は `bad_argument` `unknown_key` `layer_disabled` `limit_exceeded` `unsupported` `not_found` `path_denied` `busy` `internal`。
- 読めない行は -32700（id は null）を返して次の行へ進みます。知らない tool や提供していないレイヤーの tool、型の違う引数（`"frames":"5"` など）は -32602 です。
- 番地は整数か、`0x` / `$` を前に付けるか `h` を後ろに付けた 16 進文字列。何も付かない文字列（`"1000"`）は `bad_argument` です。バイト列は `data`（小文字 16 進）。
- `arcl_save_state` / `arcl_load_state` の `slot` は名前（`[A-Za-z0-9_-]{1,64}`）で、状態フォルダの `<slot>.x68s` に保存され、終了しても残ります。整数 0〜9 は名前 "0"〜"9" として受け付けます。`path`（許可フォルダの中）も使えます。ロードすると、保存した時点で押していた入力（キー、ジョイパッド、マウスのボタン）に戻ります。`arcl_snapshot` と `arcl_rewind` も同じです。古い版で保存したファイルには押下の記録が無いので、ロードしても今の入力のままです。
- `arcl_snapshot` の `action` は `save` / `load` / `delete` / `list`（`create` / `restore` は別名）、名前は `name`（`slot` と `snapshot_name` は別名）です。
- `frames` が上限（`arcl_run` 36000、`tap` と `arcl_type` 3600、`arcl_audio_record` 3300）を超えると `limit_exceeded`、1 未満は `bad_argument` です。`arcl_screenshot` の `grid` は元の画面のドット数での間隔で、`true` は 8 です。
- キー名は大文字小文字を区別しません。返事は小文字の正式名です。X68000 固有のキーは `rollup` `rolldown` `undo` `help` `clr` `capslock` `kigou` `break` `opt1` `opt2` `kp0`〜`kp9` `kp_period` `kp_enter` `kp_plus` `kp_minus` `kp_multiply` `kp_divide` `kp_equals` `kp_comma` `xf1`〜`xf5` `kana` `romaji` `code` `hiragana` `zenkaku` `copy` `touroku`。`equal` は `caret`（`-` の右の ^ キー）の、`scrolllock` は `touroku` の別名です。`kp_comma` から後のキーには libretro のキーが無いので、コアが X68000 のキーコードをそのまま送ります（`px68k-libretro/libretro/arcl_direct_keys.h`）。人が操作するときの COMPOSE+F1〜F10（`xf1`〜`xf5`、`kana`〜`zenkaku`）はこれまでどおりです。`f12`（コアのメニュー）は拒否します。`touroku` はキーコード 0x53 を送るだけです。MIDI の出力の入り切りはコアの設定 `px68k_midi_output` で、起動時に登録キーで MIDI を選ぶゲーム（ウルフチームの作品など）はこのキーでも人のキーボードでも同じように選べます。
- `arcl_key` / `arcl_joypad` / `arcl_mouse` の `tap` はちょうど `frames` フレーム進めます。`arcl_type` は `typed` と `dropped`（キーの無い文字は飛ばして数える）を返します。
- `arcl_input_macro` の手順は `{"tool": "arcl_key", "args": {...}}`（古い `op` 形式も受け付けます）。全手順を先に検査し、返事は `steps_completed` `frames_used` `results`、失敗時は `failed_step` と `error`。
- `arcl_screenshot` の画像は MCP の image ブロックで返ります（`image_png_base64` 欄は廃止）。`arcl_console_read` は `lines`（行の配列）を返します。`arcl_audio_record` は `frames` を進めながら録音します（古い start/stop/status も使えます）。
- `arcl_run` の `until_break` は指定したときだけ止まります。指定しない実行中のヒットや、それ以前のヒットで次の実行が止まることはありません。`text_match` は呼び出し後に新しく現れた文字だけに反応します。
- `arcl_resume` で動かしている間にブレークポイント・watchpoint に当たると、デバッガと同じく止まります。`state` は `"paused"` になり（当たったフレームの終わりで止まります）、次に進める・リセット・ロードするまで `arcl_status` と `arcl_pause` の返事に `break`（`arcl_run` と同じ形）が付きます。
- レジスタの値（`arcl_registers` `arcl_write_registers` `arcl_stack`）は `"0x"` と小文字 16 進の文字列です。入力は番地と同じく整数か 16 進文字列です。
- `arcl_step` は一覧から外しました（C68K コアは命令単位で止められません）。

## 既知の制約

- `arcl_type` と `arcl_command` では `^`、`_`、`~` と ASCII 以外の文字を入力できません（`arcl_type` は飛ばして `dropped` に数え、`arcl_command` は何も打たずにエラーにします）。
- `arcl_console_read` は半角文字の認識を対象とします。全角文字・漢字は `?` として表示される場合があります。
- 命令単位のステップ実行（`arcl_step`）はありません。代わりに `arcl_run(frames=1)`、または exec ブレークポイントと `arcl_run(until_break=true)` を使用してください。
- ブレークポイントおよび watchpoint の停止精度はフレーム単位です（当たったフレームは最後まで進みます）。ヒット報告の `pc` はアクセス時に CPU が持っていた PC で、命令の先頭番地とは限りません。`size` は常に 1 で、`value` はその 1 バイトです（バスのフックが 1 バイト単位のため）。exec ブレークポイントは、PC が範囲に入った後の次のバスアクセスで気づきます（命令の読み込みでは気づきません）。
- `x68k_opm` はこのフロントエンド独自の追跡状態です。セーブステートをロードした直後は、ゲストが OPM レジスタを書き込むまで値が 0 と表示されることがあります。

## リポジトリ構成

| パス | 内容 |
|---|---|
| `windows/` | Windows フロントエンド、MCP サーバー、CMake 設定 |
| `px68k-libretro/` | px68k-libretro コアのソース（ARCL 用の最小フックを含む） |
| `arcl_common_spec.md` | ARCL tool の機種非依存コントラクト |
| `X68030_Serenity_Spec.md` | X68030 Serenity 全体アーキテクチャ仕様書 |
| `Sylvia_Sprite_Engine_Spec.md` | ネイティブスプライトエンジン「Sylvia」詳細仕様書 |
| `Olivia_Polygon_Engine_Spec.md` | ネイティブ 3D ポリゴンエンジン「Olivia」(N3D) 詳細仕様書 |
| `.mcp.json.example` | MCP クライアント向け設定例 |
| `.codex/config.toml.example` | Codex CLI 向け設定例 |
| `LICENSE` | GNU General Public License v2 本文 |

## ライセンス・著作権表示

本プロジェクトは **無償・非営利のオープンソースソフトウェア（フリーソフト）** として、**GNU General Public License v2 (GPL v2)** の条件の下で公開・配布されています。ライセンス全文は [LICENSE](LICENSE) および [px68k-libretro/COPYING](px68k-libretro/COPYING) を参照してください。

### 非商用（無償配布）に関する注意事項

本プロジェクトに含まれる音源エミュレータ `fmgen`（[px68k-libretro/fmgen/readme.txt](px68k-libretro/fmgen/readme.txt)）およびオリジナル `WinX68k`（[px68k-libretro/doc/kero_src.txt](px68k-libretro/doc/kero_src.txt)）のライセンス条項により、**配布する際には無償のフリーソフトとすること**、また **商用利用（商用ソフトへの組み込みや有償配布等）を行わないこと** が定められています。

また、**本プロジェクトで新規に追記・実装された箇所（Windows フロントエンド、MCP サーバ、X68030 Serenity 拡張、Sylvia スプライトエンジン、Olivia 3D エンジン等）についても、オリジナル `WinX68k` のライセンス条項に準じ、配布する際には無償のフリーソフトとすること、および商用利用（商用ソフトへの組み込みや有償配布等）を行わないことを継承します。**

改変・再配布を行う場合は、これらの非商用条件および各ソースファイル内の著作権・クレジット表示をそのまま保持してください。

### 組み込みコンポーネントとクレジット

本プロジェクトは以下のオープンソース・フリーソフトウェアコンポーネントを含んでおり、それぞれのライセンス（いずれも GPL v2 と両立）および著作権表示に従います。

- **WinX68k / Keropi** — Copyright (c) 2000-02 Kenjo (けんじょ) ([px68k-libretro/doc/kero_src.txt](px68k-libretro/doc/kero_src.txt))
- **xkeropi / PEACE** — Copyright (c) 2003, 2008 NONAKA Kimihiro / Copyright 2000 Masaru OKI (BSD License, [px68k-libretro/libretro/windraw.c](px68k-libretro/libretro/windraw.c), [px68k-libretro/libretro/peace.c](px68k-libretro/libretro/peace.c))
- **px68k / px68k-libretro** — Hissorii, Awed, libretro contributors (GPL v2, [px68k-libretro/COPYING](px68k-libretro/COPYING))
- **FM Sound Generator (fmgen)** — Copyright (C) 1998-2003 cisc ([px68k-libretro/fmgen/readme.txt](px68k-libretro/fmgen/readme.txt))
- **Mercury-Unit V4 (MU4) Register Core (XEiJ derived)** — Copyright Makoto Kamada / XEiJ ([px68k-libretro/x68k/mercury_mu4.c](px68k-libretro/x68k/mercury_mu4.c))
- **C68K M68000 Emulation Core** — Copyright 2003-2004 Stephane Dallongeville (GPL v2)
- **Musashi M68000/020/030/040 Processor Emulator** — Copyright 1998-2002 Karl Stenerud (MIT License, [px68k-libretro/m68000/musashi/m68k.h](px68k-libretro/m68000/musashi/m68k.h))
- **68060 Control-Register Overlay (Hatari cross-checked)** — Bernd Schmidt, Toni Wilen and contributors (GPL-2.0-or-later, [px68k-libretro/m68000/musashi/m68k060.h](px68k-libretro/m68000/musashi/m68k060.h))
- **68851/68030/68040 PMMU & MB89352 SPC (MAME derived)** — R. Belmont, Nicola Salmoria and the MAME Team (BSD-3-Clause / GPL-2.0+, [px68k-libretro/m68000/musashi/m68kmmu.h](px68k-libretro/m68000/musashi/m68kmmu.h), [px68k-libretro/x68k/spc030.c](px68k-libretro/x68k/spc030.c))
- **SoftFloat IEC/IEEE Floating-Point Arithmetic Package** — John R. Hauser / MAME adaptation (BSD-style / Public Domain, [px68k-libretro/m68000/musashi/softfloat/README.txt](px68k-libretro/m68000/musashi/softfloat/README.txt))
- **libretro-common** — Copyright (C) 2010-2020 The RetroArch team (MIT / GPL)

### 実機 ROM / BIOS / ディスクイメージについて

X68000 実機の BIOS / CG-ROM（`iplrom.dat`, `cgrom.dat`, `iplrom30.dat`, `rom30.dat` 等）、Human68k システムディスク、および市販ソフトウェアのディスクイメージの権利は、シャープ株式会社および各権利者に帰属します。それらのファイルは本リポジトリのライセンス対象ではなく、一切同梱・再配布してはいけません。
