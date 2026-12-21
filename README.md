# pico_bt_usjis

[![Build](https://github.com/geshioko/pico_bt_usjis/actions/workflows/build.yml/badge.svg)](https://github.com/geshioko/pico_bt_usjis/actions/workflows/build.yml)
[![License: MIT](https://img.shields.io/badge/License-MIT-blue.svg)](LICENSE)

Use a **US-layout Bluetooth keyboard on a computer set to the Japanese (JIS)
layout** (or a JIS keyboard on a computer set to the US layout). A Raspberry
Pi Pico W / Pico 2 W connects to the keyboard over Bluetooth (Classic or BLE)
and shows up on the computer as a USB keyboard, converting every symbol key so
that what you type matches the key caps. A short press of the BOOTSEL button
switches between no conversion, US → JIS and JIS → US.

> **日本語での概要**
> US 配列の Bluetooth キーボードを、日本語 (JIS) 配列に設定した PC でそのまま使うための
> Raspberry Pi Pico W / Pico 2 W 用ファームウェアです。Pico W が Bluetooth (Classic / BLE)
> でキーボードとつながり、USB キーボードとして PC に入力します。その際、記号キーを
> JIS 配列用のキーコードに変換するので、キートップどおりの文字が入力されます。
> 逆向き (JIS 配列のキーボードを US 配列に設定した PC で使う) の変換もできます。
> BOOTSEL ボタンを押すたびに 変換なし → US→JIS → JIS→US と切り替わり、選んだモードは
> 保存されます (最初は変換なし)。US→JIS のときは Ctrl+Space で IME の切り替え
> (半角/全角) もできます。一度ペアリングすれば、以後は自動で再接続します。
> BOOTSEL ボタンを 3 秒長押しすると再ペアリングできます。
>
> もともとは、リモートデスクトップで日本語 (JIS) 配列に設定された PC へ、英語 (US) 配列の
> キーボードから正しく入力するために作りました。

## Background

This project was made to type on a **remote desktop whose PC is set to the
Japanese (JIS) keyboard layout, using an English (US) keyboard**.

Remote desktop sends the *positions* of the keys pressed, and the remote PC
turns them into characters with its own layout. With a US keyboard and a JIS
remote PC, the symbol keys come out wrong: Shift+2 types `"` instead of `@`,
`[` types `@`, and so on. Changing the layout of the remote PC is not always
possible or wanted.

The Pico sits between the keyboard and the PC running the remote desktop
client and sends the JIS key for every US symbol. The remote PC then types
exactly what is printed on the US key caps, without changing any settings.
The same works for a local PC set to the JIS layout.

## Features

- **BT Classic and BLE keyboards** – tries Classic first, then BLE (configurable)
- **US → JIS conversion** – symbols such as `@`, `^`, `_`, `=`, `[`, `]`, `\`, `|`, `:`, `'` and `~` land on the right JIS keys, including the JIS-only RO (0x87) and YEN (0x89) keys
- **JIS → US conversion** – the reverse, for a JIS keyboard on a computer set to the US layout
- **Conversion modes on the BOOTSEL button** – none, US → JIS or JIS → US, remembered in flash
- **IME toggle** – Ctrl+Space sends Hankaku/Zenkaku (US → JIS mode)
- **Pair once** – the keyboard is remembered in flash and reconnects by itself after a disconnect, keyboard sleep or a power cycle
- **Re-pairing with the BOOTSEL button** – hold it for 3 seconds to forget the keyboard and pair a new one
- **Status LED** and a **USB serial log**

## Hardware

- Raspberry Pi **Pico W** or **Pico 2 W** (the on-board CYW43 chip provides Bluetooth)
- A US-layout Bluetooth keyboard (BT Classic or BLE)
- A computer with the keyboard layout set to **Japanese (JIS)**
- A micro-USB cable that carries data (a charge-only cable will not work)

For JIS → US: a JIS-layout Bluetooth keyboard and a computer set to the US layout.

### Connection

```text
┌─────────────────────┐                ┌─────────────────────┐              ┌─────────────────────┐
│ US-layout           │   Bluetooth    │ Raspberry Pi        │     USB      │ Computer            │
│ Bluetooth keyboard  │ ─ ─ ─ ─ ─ ─ ─▶ │ Pico W / Pico 2 W   │ ───────────▶ │ keyboard layout:    │
│ (Classic or BLE)    │   (wireless)   │                     │ power + data │ Japanese (JIS)      │
└─────────────────────┘                └─────────────────────┘              └─────────────────────┘
```

The USB cable is the only wire: it powers the Pico, and the Pico shows up on
the computer as a USB keyboard (plus a mouse and a serial port for the log).
The keyboard connects over Bluetooth.

**Optional: serial log over UART.** The log is also available on the USB
serial port, so this is only needed for debugging without USB, e.g. with a
3.3 V USB-serial adapter:

```text
Pico W / Pico 2 W                USB-serial adapter (3.3 V logic)
pin 1  GP0 (UART0 TX)  ───────▶  RX
pin 3  GND             ────────  GND
                                 115200 baud, 8N1
```

## Quick Start

1. Download `pico_bt_usjis-pico_w.uf2` (Pico W) or
   `pico_bt_usjis-pico2_w.uf2` (Pico 2 W) from the
   [Releases](https://github.com/geshioko/pico_bt_usjis/releases) page,
   or [build it yourself](#building-from-source).
2. Hold **BOOTSEL** while plugging the Pico into your computer, then copy the
   UF2 file to the `RPI-RP2` / `RP2350` drive.
3. Put the keyboard in **pairing mode**. The Pico finds it and connects
   (see [Usage](#usage)).
4. Choose the conversion with **BOOTSEL** (it starts with no conversion):
   press it twice for US → JIS. The choice is remembered.

## Building from Source

The firmware uses only the [Raspberry Pi Pico SDK](https://github.com/raspberrypi/pico-sdk)
(2.x) and the libraries that come with it: BTstack, TinyUSB and the CYW43 driver.

**VS Code**: open the folder with the
[Raspberry Pi Pico extension](https://marketplace.visualstudio.com/items?itemName=raspberry-pi.raspberry-pi-pico)
and run *Compile Project*. The extension installs SDK 2.2.0 and the toolchain.

**Command line**: needs CMake ≥ 3.13, `arm-none-eabi-gcc` and the Pico SDK.
If the VS Code extension is installed, the SDK and the toolchain under
`~/.pico-sdk` are found automatically; otherwise set `PICO_SDK_PATH`.

```bash
git clone https://github.com/geshioko/pico_bt_usjis.git
cd pico_bt_usjis

# Pico W  -> build/pico_bt_usjis.uf2
cmake -S . -B build
cmake --build build -j

# Pico 2 W -> build-pico2_w/pico_bt_usjis.uf2
# (a build directory is for one board only, so use a separate one)
cmake -S . -B build-pico2_w -DPICO_BOARD=pico2_w
cmake --build build-pico2_w -j
```

Add `-G Ninja` to the first `cmake` command to build with Ninja (it must be on
`PATH`; the VS Code extension keeps its copy in `~/.pico-sdk/ninja/`).

To flash without the BOOTSEL drive, use
[picotool](https://github.com/raspberrypi/picotool):
`picotool load -x build/pico_bt_usjis.uf2 -f`
(`-f` reboots a running Pico into BOOTSEL mode first, `-x` starts the program afterwards).

## Usage

### First Pairing

1. Plug the Pico into the computer. The LED blinks slowly while it scans.
2. Put the keyboard in **pairing mode**.
3. The LED blinks fast while connecting. If the keyboard asks for a PIN, type
   `0000` + Enter on it. If a passkey appears in the [serial log](#serial-log),
   type that + Enter.
4. When the keyboard is connected, the LED blinks quickly 3 or 4 times and then
   goes off. From now on it is the only keyboard the Pico accepts.

### Reconnection

After a disconnect, keyboard sleep or a power cycle, the LED flashes briefly
every 1.5 seconds while the Pico waits for the saved keyboard.
**Press a key on the keyboard** (or switch it on) and it reconnects.

- **BT Classic**: the keyboard connects to the Pico. Right after booting, the
  Pico also tries to connect to the keyboard 3 times, 10 seconds apart.
- **BLE**: the Pico connects as soon as the keyboard advertises, including
  keyboards that change their Bluetooth address.

### BOOTSEL Button

| Action | Effect |
| --- | --- |
| Short press | Next conversion mode: None → US → JIS → JIS → US → None (the LED blinks quickly 1 / 2 / 3 times). All keys are released first, and the mode is saved in flash |
| Hold 3 seconds | Forget the saved keyboard and all pairing information, then start pairing (the LED blinks quickly 5 times). The conversion mode is kept |

Hold BOOTSEL to switch to a different keyboard, or when the saved keyboard was
paired with another device in the meantime and no longer reconnects.

### Typing

The conversion mode is chosen with the [BOOTSEL button](#bootsel-button) and
shown in the [serial log](#serial-log) at startup and after every change:

| Mode | Keyboard | Computer set to | Keys |
| --- | --- | --- | --- |
| None (default) | any | any | Sent unchanged |
| US → JIS | US layout | Japanese (JIS) | Converted as in the [US → JIS mapping](#key-mapping-us--jis) |
| JIS → US | JIS layout | US | Converted as in the [JIS → US mapping](#key-mapping-jis--us) |

- **Ctrl+Space** toggles the IME (Hankaku/Zenkaku) in US → JIS mode. In the
  other modes it is sent unchanged.
- While Ctrl is held, keys are sent unconverted, so shortcuts keep their physical key.

### LED

| Pattern | Meaning |
| --- | --- |
| Slow blink (1 s) | Scanning for a keyboard (pairing) |
| Fast blink (250 ms) | Keyboard found, connecting / pairing |
| Short flash every 1.5 s | Waiting for the saved keyboard to reconnect |
| Off | Connected (on with `LED_ON_WHEN_CONNECTED`) |
| Brief flash (50 ms) | Key activity (only with `BLINK_MODE`; a brief off with `LED_ON_WHEN_CONNECTED`) |
| 3 / 4 quick blinks | Connected over BT Classic / BLE |
| 1 / 2 / 3 quick blinks | BOOTSEL pressed: conversion mode is now None / US → JIS / JIS → US |
| 5 quick blinks | BOOTSEL held: keyboard forgotten, pairing mode |
| Very slow blink (2 s) | No keyboard found, retrying in 5 s |

### Serial Log

The Pico shows up as a USB keyboard/mouse **and** a USB serial port (any baud
rate). The log is also printed on UART0 (GP0 = TX, 115200 baud). The firmware
waits 3 seconds after power-up so that there is time to open a serial monitor.

## Key Mapping (US → JIS)

Same as `us_to_jis_map` in [`src/key_convert.c`](src/key_convert.c):

| Char | US HID | US Shift | JIS HID (JIS key) | JIS Shift |
| --- | --- | --- | --- | --- |
| `@` | 0x1F (2) | Yes | 0x2F (`@`) | No |
| `^` | 0x23 (6) | Yes | 0x2E (`^`) | No |
| `&` | 0x24 (7) | Yes | 0x23 (6) | Yes |
| `*` | 0x25 (8) | Yes | 0x34 (`:`) | Yes |
| `(` | 0x26 (9) | Yes | 0x25 (8) | Yes |
| `)` | 0x27 (0) | Yes | 0x26 (9) | Yes |
| `_` | 0x2D (`-`) | Yes | 0x87 (RO) | Yes |
| `=` | 0x2E (`=`) | No | 0x2D (`-`) | Yes |
| `+` | 0x2E (`=`) | Yes | 0x33 (`;`) | Yes |
| `[` | 0x2F (`[`) | No | 0x30 (`[`) | No |
| `{` | 0x2F (`[`) | Yes | 0x30 (`[`) | Yes |
| `]` | 0x30 (`]`) | No | 0x31 (`]`) | No |
| `}` | 0x30 (`]`) | Yes | 0x31 (`]`) | Yes |
| `\` | 0x31 (`\`) | No | 0x87 (RO) | No |
| `\|` | 0x31 (`\`) | Yes | 0x89 (YEN) | Yes |
| `:` | 0x33 (`;`) | Yes | 0x34 (`:`) | No |
| `'` | 0x34 (`'`) | No | 0x24 (7) | Yes |
| `"` | 0x34 (`'`) | Yes | 0x1F (2) | Yes |
| `` ` `` | 0x35 (`` ` ``) | No | 0x2F (`@`) | Yes |
| `~` | 0x35 (`` ` ``) | Yes | 0x2E (`^`) | Yes |

All other keys (letters, digits, `! # $ % ; , . / < > ?`, function keys, …)
are sent unchanged.

## Key Mapping (JIS → US)

Same as `jis_to_us_map` in [`src/key_convert.c`](src/key_convert.c):

| Char | JIS HID (JIS key) | JIS Shift | US HID (US key) | US Shift |
| --- | --- | --- | --- | --- |
| `"` | 0x1F (2) | Yes | 0x34 (`'`) | Yes |
| `&` | 0x23 (6) | Yes | 0x24 (7) | Yes |
| `'` | 0x24 (7) | Yes | 0x34 (`'`) | No |
| `(` | 0x25 (8) | Yes | 0x26 (9) | Yes |
| `)` | 0x26 (9) | Yes | 0x27 (0) | Yes |
| (none) | 0x27 (0) | Yes | nothing is sent | – |
| `=` | 0x2D (`-`) | Yes | 0x2E (`=`) | No |
| `^` | 0x2E (`^`) | No | 0x23 (6) | Yes |
| `~` | 0x2E (`^`) | Yes | 0x35 (`` ` ``) | Yes |
| `¥` (sent as `\`) | 0x89 (YEN) | No | 0x31 (`\`) | No |
| `\|` | 0x89 (YEN) | Yes | 0x31 (`\`) | Yes |
| `@` | 0x2F (`@`) | No | 0x1F (2) | Yes |
| `` ` `` | 0x2F (`@`) | Yes | 0x35 (`` ` ``) | No |
| `[` | 0x30 (`[`) | No | 0x2F (`[`) | No |
| `{` | 0x30 (`[`) | Yes | 0x2F (`[`) | Yes |
| `]` | 0x32 or 0x31 (`]`) | No | 0x30 (`]`) | No |
| `}` | 0x32 or 0x31 (`]`) | Yes | 0x30 (`]`) | Yes |
| `+` | 0x33 (`;`) | Yes | 0x2E (`=`) | Yes |
| `:` | 0x34 (`:`) | No | 0x33 (`;`) | Yes |
| `*` | 0x34 (`:`) | Yes | 0x25 (8) | Yes |
| `\` | 0x87 (RO) | No | 0x31 (`\`) | No |
| `_` | 0x87 (RO) | Yes | 0x2D (`-`) | Yes |

All other keys (letters, digits, `! # $ % - ; , . / < > ?`, function keys, …)
are sent unchanged. That includes Hankaku/Zenkaku (0x35), which types `` ` ``
on a computer set to the US layout, and Henkan, Muhenkan and Kana.

## Configuration

Settings are in [`include/config.h`](include/config.h):

| Setting | Default | Meaning |
| --- | --- | --- |
| `SCAN_MODE` | `SCAN_MODE_BOTH` | `SCAN_MODE_BT_CLASSIC`, `SCAN_MODE_BLE`, or `SCAN_MODE_BOTH` (Classic scan for 10 s, then BLE for 15 s) |
| `DEFAULT_CONVERT_MODE` | `KC_MODE_NONE` | Conversion mode until one is chosen with BOOTSEL: `KC_MODE_NONE`, `KC_MODE_US2JIS` or `KC_MODE_JIS2US` |
| `LED_ON_WHEN_CONNECTED` | `0` | `1` keeps the LED on while connected (default: off, so it does not light all the time) |
| `BLINK_MODE` | `0` | `1` pulses the LED briefly on every key press while connected |
| `DEBUG_MODE` | `0` | `1` also logs every key event and raw report |
| `USB_VID` / `USB_PID` | `0xCafe` / `0x4A15` | USB IDs. `0xCafe` is the TinyUSB test VID, fine for personal use |
| `BOOTSEL_LONG_PRESS_MS` | `3000` | How long to hold BOOTSEL to start re-pairing |
| `BOOTSEL_DEBOUNCE_MS` | `30` | BOOTSEL presses and releases shorter than this are ignored |

`SCAN_MODE` and `DEBUG_MODE` can also be set when configuring:
`cmake -S . -B build -DUS2JIS_SCAN_MODE=SCAN_MODE_BLE -DUS2JIS_DEBUG_MODE=1`.
Timeouts and LED timings are also in `config.h`.

## Troubleshooting

- **The keyboard is not found**: make sure it is in pairing mode while the LED
  blinks slowly. If it was paired with the Pico before, hold BOOTSEL for 3 s first.
  Try `SCAN_MODE_BT_CLASSIC` or `SCAN_MODE_BLE` if the keyboard supports both.
- **The saved keyboard does not reconnect** (short flashes forever): press a
  key on it. If it was paired with another device meanwhile, hold BOOTSEL for
  3 s and pair again.
- **Wrong symbols**: check the conversion mode (each BOOTSEL press shows the
  new mode with 1 / 2 / 3 blinks, and the serial log names it). US → JIS needs a
  US keyboard and a computer set to Japanese (JIS); JIS → US needs a JIS
  keyboard and a computer set to US.
- **Ctrl+Space does not switch the IME**: it works in US → JIS mode only. Check
  that the IME reacts to the Hankaku/Zenkaku key.
- **A key seems stuck**: unplug the Pico and plug it in again. A BOOTSEL press
  also releases all keys, but it changes the conversion mode.
- **Anything else**: open the serial log (set `DEBUG_MODE` to `1` for details).

## How It Works

```text
Bluetooth keyboard ──BTstack──▶ key_convert ──TinyUSB──▶ computer
  (Classic / BLE)               none / US→JIS /          (HID keyboard + mouse, CDC log)
                                JIS→US
```

Everything runs in one main loop (`pico_cyw43_arch_poll`), so Bluetooth
callbacks can update the USB reports without locking. Key sequences such as
"release Shift, press @" are queued with a short gap between reports instead of
blocking delays.

```text
.
├── CMakeLists.txt
├── pico_sdk_import.cmake
├── include/
│   ├── config.h            User settings and timing constants
│   ├── app.h               Connection states, callbacks from bt_host to main
│   ├── bt_host.h
│   ├── key_convert.h
│   ├── settings.h
│   ├── usb_hid.h
│   ├── cdc_stdio.h
│   ├── btstack_config.h    BTstack configuration
│   └── tusb_config.h       TinyUSB configuration
└── src/
    ├── main.c              Main loop, connection state machine, LED, BOOTSEL
    ├── bt_host.c           Classic inquiry + L2CAP HID channels, BLE scan + pairing +
    │                       HID-over-GATT client, saved keyboard and reconnection
    ├── key_convert.c       Conversion modes, US→JIS / JIS→US tables, Ctrl+Space IME toggle,
    │                       Shift handling
    ├── settings.c          Conversion mode saved in flash
    ├── usb_hid.c           Keyboard/mouse reports and the send queue
    ├── usb_descriptors.c   USB descriptors: CDC (log) + HID (keyboard ID 1, mouse ID 2)
    └── cdc_stdio.c         printf() → USB CDC
```

- **JIS keys**: the keyboard report descriptor allows usages 0x00–0xFF, so the
  RO (0x87) and YEN (0x89) keys can be sent.
- **Release tracking**: every key is released with the exact code it was pressed with,
  even if Shift changes in between.
- **Key repeat**: a key that needs another Shift state on the computer (e.g. `@`
  in US → JIS: Shift+2 on the keyboard, the JIS `@` key without Shift) is held
  with that Shift state, so the computer's key repeat types the right character.
  While it is held, the computer sees that Shift state, not the keyboard's. It
  ends when the key is released, another key is pressed or a modifier changes.
  If a held key would stand for another character after a Shift/Ctrl change
  (e.g. JIS → US: `2` held, then Shift), it is released on the computer so that
  it does not repeat the wrong character.
- **Pairing data**: link keys, BLE bonding information, the saved keyboard and
  the conversion mode are stored in the last flash sectors (BTstack storage of the Pico SDK). They survive
  firmware updates and are only lost on a full flash erase.

## Known Limitations

- Only one keyboard is connected and remembered at a time.
- BT Classic keyboards are read as boot-style reports (report ID 1, 8 bytes).
- 6-key rollover (no NKRO).
- Pairing uses "Just Works" or a PIN/passkey typed on the keyboard. Keyboards
  that require the host to display or confirm a code may not pair.
- No separate mouse: only one Bluetooth device is connected, and it is meant to be
  the keyboard. Pointer input is passed through only for BLE keyboards with a
  built-in trackpad or pointing stick (not tested).

## Development

Most of the code in this project was written with [Claude Code](https://claude.com/claude-code) (Anthropic's AI coding assistant), then reviewed and tested on real hardware before being committed.
Commits made with Claude Code carry a `Co-Authored-By: Claude` trailer.
