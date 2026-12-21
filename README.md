# pico_bt_usjis

[![Build](https://github.com/geshioko/pico_bt_usjis/actions/workflows/build.yml/badge.svg)](https://github.com/geshioko/pico_bt_usjis/actions/workflows/build.yml)
[![License: MIT](https://img.shields.io/badge/License-MIT-blue.svg)](LICENSE)

US 配列の Bluetooth キーボードを、日本語 (JIS) 配列に設定した PC でキートップどおりに使うための Raspberry Pi Pico W / Pico 2 W 用ファームウェアです。逆の組み合わせ (JIS 配列のキーボードと US 配列の PC) にも対応しています。

もともとは、リモートデスクトップ先の JIS 配列の PC に US 配列のキーボードで入力するために作りました。接続先 PC の設定を変える必要はありません。

<details>
<summary>English summary</summary>

Firmware for the Raspberry Pi Pico W / Pico 2 W. It connects to a Bluetooth
keyboard (Classic or BLE), shows up on the computer as a USB keyboard and
converts the symbol keys, so that a US keyboard types what its key caps show on
a computer set to the Japanese (JIS) layout (US2JIS), or a JIS keyboard on a
computer set to US (JIS2US).

- **Flash**: download the UF2 for your board from [Releases](https://github.com/geshioko/pico_bt_usjis/releases), hold BOOTSEL while plugging in the Pico and copy the file to the drive that appears.
- **Pair**: put the keyboard in pairing mode (PIN: `0000` + Enter). It reconnects by itself afterwards.
- **BOOTSEL**: a short press switches None → US2JIS → JIS2US → None (the LED blinks 1 / 2 / 3 times; the mode is saved). Hold it for 3 s to forget the keyboard and pair again.

</details>

## 変換モード

| モード | キーボード | PC のキーボード配列 |
| --- | --- | --- |
| 変換なし (初期設定) | どれでも | どれでも |
| US2JIS | US 配列 | 日本語 (JIS) |
| JIS2US | JIS 配列 | US |

- US2JIS では **Ctrl+Space** で IME を切り替えます (半角/全角キーを送ります)。
- Ctrl を押している間は変換しません。ショートカットはキーの位置どおりに使えます。
- 何がどう変わるかは [変換表](#変換表) を見てください。

## 必要なもの

- Raspberry Pi **Pico W** または **Pico 2 W**
- Bluetooth キーボード (Classic / BLE どちらでも)
- データ通信できる micro-USB ケーブル (給電と通信をこの 1 本で行います)

### なぜ Pico W なのか

- **BT Classic と BLE の両方に対応**: Pico W / Pico 2 W の無線チップ (CYW43439) は両方を扱えます。Classic にしか対応していない古いキーボードも、BLE にしか対応していないキーボードもつなげます。
- **USB キーボードになれる**: USB デバイス機能があるので、PC からは普通の USB キーボードに見えます。PC にソフトを入れたり設定を変えたりする必要はなく、PC に Bluetooth がなくても使えます。
- この 2 つを両方満たすボードは意外と少ないです。たとえば ESP32 は Classic と BLE に対応していますが USB キーボードになれません。ESP32-S3 や nRF52840 は USB キーボードになれますが、Bluetooth は BLE だけです。
- 安くて手に入りやすいのも理由です。

## 使い方

1. **書き込み**: [Releases](https://github.com/geshioko/pico_bt_usjis/releases) から `pico_bt_usjis-pico_w.uf2` (Pico W) か `pico_bt_usjis-pico2_w.uf2` (Pico 2 W) をダウンロードします。BOOTSEL ボタンを押したまま Pico を PC につなぎ、表示されたドライブにコピーします。
2. **ペアリング**: キーボードをペアリングモードにします。PIN を求められたら、キーボードで `0000` + Enter を入力します。つながると LED が 3〜4 回点滅して消えます。
3. **モード選択**: BOOTSEL ボタンを短く押して変換モードを選びます。選んだモードは保存されます。

一度ペアリングすれば、次からはキーボードのキーを押すだけで自動的に再接続します。

### BOOTSEL ボタン

| 操作 | 動作 |
| --- | --- |
| 短く押す | 変換モードを 変換なし → US2JIS → JIS2US → 変換なし の順に切り替える (LED が 1 / 2 / 3 回点滅) |
| 3 秒長押し | 記憶したキーボードを消去して、ペアリングをやり直す (LED が 5 回点滅)。変換モードは残る |

### LED

| LED | 状態 |
| --- | --- |
| ゆっくり点滅 (1 秒) | キーボードを探している |
| 速い点滅 | キーボードに接続している |
| 1.5 秒ごとに短く光る | 記憶したキーボードの再接続を待っている |
| とてもゆっくり点滅 (2 秒) | 見つからなかった (5 秒後にもう一度探す) |
| 消灯 | 接続済み |
| 3 / 4 回点滅 | Classic / BLE で接続した |
| 1 / 2 / 3 回点滅 | 変換モードが 変換なし / US2JIS / JIS2US になった |
| 5 回点滅 | ペアリング情報を消去した |

### OLED 表示 (任意)

0.96 インチの SSD1306 (128×64、I2C) をつなぐと、状態を文字で表示します。つながっていなければ今までどおり動きます (起動時に自動で検出します)。

| OLED | Pico W / Pico 2 W |
| --- | --- |
| VCC | 3V3 (36 番ピン) |
| GND | GND (38 番ピンなど) |
| SDA | GP4 (6 番ピン) |
| SCL | GP5 (7 番ピン) |

- 上 2 行に変換モードを大きく、その下に接続状態、次にすること、記憶したキーボード、USB の状態を表示します。
- キーボードと USB の両方がつながって 10 秒たつと、下の文字が右へスライドして消え、代わりにタイピング波形 (打鍵の速さの棒グラフ、左から右へ流れる) が出ます。切断などで状態が変わると、文字がすぐ戻ります。
- ペアリング中にパスキーの入力を求められたときは、キーボードで打つ 6 桁の数字を表示します。
- BOOTSEL を押すと: モードを変えたときは上の帯が一瞬反転し、新しいモードの意味 (例: `US keyboard -> PC set to JIS`) を 2 秒表示します。0.5 秒以上押し続けると長押しまでの進み具合をバーで表示し、3 秒に達すると「Keyboard forgotten」を表示します。
- 焼き付きを防ぐため、キー入力も表示の変化もないまま 30 秒たつと暗くなり、5 分たつと消えます。キーを押すか表示が変わると元に戻ります (Shift などを押せば、何も入力せずに確認できます)。表示中は、上のモード表示が 1 秒に 2 ピクセルの速さで左右に往復し、全体も 1 分ごとに 1 ピクセルずつずれます。
- I2C アドレスは 0x3C と 0x3D のどちらでも動きます。上下が逆なら `OLED_ROTATE_180` を `1` にします。
- 1.3 インチのモジュールは中身が SH1106 のことが多く、その場合は正しく表示されません。

## 変換表

表にないキー (英字、数字、`! # $ %` など) はそのまま送ります。

<details>
<summary>US2JIS (US 配列のキーボード、JIS 配列の PC)</summary>

| 文字 | キーボードで押すキー | PC に送るキー |
| --- | --- | --- |
| `@` | Shift+`2` | `@` |
| `^` | Shift+`6` | `^` |
| `&` | Shift+`7` | Shift+`6` |
| `*` | Shift+`8` | Shift+`:` |
| `(` | Shift+`9` | Shift+`8` |
| `)` | Shift+`0` | Shift+`9` |
| `_` | Shift+`-` | Shift+`ろ` |
| `=` | `=` | Shift+`-` |
| `+` | Shift+`=` | Shift+`;` |
| `[` `{` | `[` / Shift+`[` | `[` / Shift+`[` (キーの位置が違う) |
| `]` `}` | `]` / Shift+`]` | `]` / Shift+`]` (キーの位置が違う) |
| `\` | `\` | `ろ` |
| `\|` | Shift+`\` | Shift+`¥` |
| `:` | Shift+`;` | `:` |
| `'` | `'` | Shift+`7` |
| `"` | Shift+`'` | Shift+`2` |
| `` ` `` | `` ` `` | Shift+`@` |
| `~` | Shift+`` ` `` | Shift+`^` |

</details>

<details>
<summary>JIS2US (JIS 配列のキーボード、US 配列の PC)</summary>

| 文字 | キーボードで押すキー | PC に送るキー |
| --- | --- | --- |
| `"` | Shift+`2` | Shift+`'` |
| `&` | Shift+`6` | Shift+`7` |
| `'` | Shift+`7` | `'` |
| `(` | Shift+`8` | Shift+`9` |
| `)` | Shift+`9` | Shift+`0` |
| (なし) | Shift+`0` | 何も送らない |
| `=` | Shift+`-` | `=` |
| `^` | `^` | Shift+`6` |
| `~` | Shift+`^` | Shift+`` ` `` |
| `¥` (`\` になる) | `¥` | `\` |
| `\|` | Shift+`¥` | Shift+`\` |
| `@` | `@` | Shift+`2` |
| `` ` `` | Shift+`@` | `` ` `` |
| `[` `{` | `[` / Shift+`[` | `[` / Shift+`[` (キーの位置が違う) |
| `]` `}` | `]` / Shift+`]` | `]` / Shift+`]` (キーの位置が違う) |
| `+` | Shift+`;` | Shift+`=` |
| `:` | `:` | Shift+`;` |
| `*` | Shift+`:` | Shift+`8` |
| `\` | `ろ` | `\` |
| `_` | Shift+`ろ` | Shift+`-` |

半角/全角・変換・無変換・かなキーはそのまま送ります (US 配列の PC では、半角/全角キーで `` ` `` が入力されます)。

</details>

HID の usage コードは [`src/key_convert.c`](src/key_convert.c) の変換表にあります。

## トラブルシューティング

- **キーボードが見つからない**: LED がゆっくり点滅している間に、キーボードをペアリングモードにしてください。以前ペアリングしたキーボードなら、先に BOOTSEL を 3 秒長押しします。
- **再接続しない**: キーボードのキーを押してください。その間に別の機器とペアリングしていたら、BOOTSEL を長押ししてペアリングし直します。
- **記号がおかしい**: 変換モードと PC のキーボード配列が [変換モード](#変換モード) の表どおりか確認してください。
- **キーが押しっぱなしになった**: Pico を挿し直してください。
- **ログを見たい**: Pico は USB シリアルポートとしても見えます (ボーレートは任意)。UART0 (GP0 = TX、115200 baud) にも出ます。電源を入れてから 3 秒待って動き始めるので、その間にシリアルモニターを開いてください。

## 設定

[`include/config.h`](include/config.h) を変更してビルドし直します。

| 設定 | 初期値 | 内容 |
| --- | --- | --- |
| `DEFAULT_CONVERT_MODE` | `KC_MODE_NONE` | 最初の変換モード (`KC_MODE_US2JIS` / `KC_MODE_JIS2US` も可) |
| `SCAN_MODE` | `SCAN_MODE_BOTH` | `SCAN_MODE_BOTH` は Classic を 10 秒、次に BLE を 15 秒探す。`SCAN_MODE_BT_CLASSIC` / `SCAN_MODE_BLE` で片方だけ |
| `LED_ON_WHEN_CONNECTED` | `0` | `1` で接続中は LED を点灯 |
| `BLINK_MODE` | `0` | `1` でキーを押すたびに LED を一瞬光らせる |
| `DEBUG_MODE` | `0` | `1` でキー入力の詳細もログに出す |
| `BOOTSEL_LONG_PRESS_MS` | `3000` | 長押しと判定する時間 |
| `OLED_I2C_SDA_PIN` / `OLED_I2C_SCL_PIN` | `4` / `5` | OLED をつなぐピン |
| `OLED_ROTATE_180` | `0` | `1` で OLED の表示を上下逆にする |
| `OLED_DIM_MS` / `OLED_OFF_MS` | `30000` / `300000` | OLED を暗くする / 消すまでの時間 (`0` でしない) |
| `OLED_INFO_HIDE_MS` | `10000` | OLED の下の文字をタイピング波形に切り替えるまでの時間 (`0` で切り替えない) |

USB の VID/PID、各種タイミングも `config.h` にあります。

## ビルド

[Raspberry Pi Pico SDK](https://github.com/raspberrypi/pico-sdk) 2.x を使います。VS Code なら [Raspberry Pi Pico 拡張機能](https://marketplace.visualstudio.com/items?itemName=raspberry-pi.raspberry-pi-pico) でフォルダーを開き、*Compile Project* を実行するだけです (SDK も自動で入ります)。

コマンドラインの場合:

```bash
# Pico W -> build/pico_bt_usjis.uf2
cmake -S . -B build
cmake --build build -j

# Pico 2 W -> build-pico2_w/pico_bt_usjis.uf2 (ビルドディレクトリを分ける)
cmake -S . -B build-pico2_w -DPICO_BOARD=pico2_w
cmake --build build-pico2_w -j
```

SDK が `~/.pico-sdk` (VS Code 拡張機能の場所) 以外にあるときは `PICO_SDK_PATH` を設定してください。[picotool](https://github.com/raspberrypi/picotool) があれば、`picotool load -x build/pico_bt_usjis.uf2 -f` で BOOTSEL を押さずに書き込めます。

## 仕組み

BTstack でキーボードの入力を受け取り、`key_convert` で変換して、TinyUSB で USB キーボードとして送ります。すべて 1 つのメインループで動きます。

| ファイル | 役割 |
| --- | --- |
| `src/main.c` | メインループ、接続の状態遷移、LED、BOOTSEL |
| `src/bt_host.c` | Bluetooth (Classic / BLE) の接続、ペアリング、再接続 |
| `src/key_convert.c` | 変換モードと変換表 |
| `src/usb_hid.c`, `src/usb_descriptors.c` | USB キーボード/マウスと送信キュー |
| `src/settings.c` | 変換モードの保存 |
| `src/display.c` | OLED (SSD1306) の状態表示 |
| `include/config.h` | 設定 |

ペアリング情報と変換モードはフラッシュの最後の領域に保存され、ファームウェアを更新しても残ります。変換モードは変えたときだけ書き込むので、フラッシュの寿命は気にしなくて大丈夫です。

## 制限事項

- つなげるキーボードは 1 台だけです。同時押しは 6 キーまでです。
- ペアリングは、操作不要のもの (Just Works) か、キーボードで PIN/パスキーを入力するものだけに対応しています。
- Shift の有無を入れ替えて送る記号 (例: US2JIS の `@`) を押している間は、PC からは Shift が逆に見えます。キーリピートで正しい文字を出すためです。
- マウスはつなげません。

## 開発について

コードの大部分は [Claude Code](https://claude.com/claude-code) (Anthropic の AI コーディングアシスタント) で書いています。
