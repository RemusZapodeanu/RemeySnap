# QuickSnap

**The Windows Snipping Tool kept lagging on me, so I made a lightweight upgrade.**

It was slowest exactly when my CPU was busy and I needed a quick screenshot. QuickSnap is what I use instead: a blazing-fast, ultra-lightweight, native C++ / Win32 tool engineered to do one thing exceptionally well: grab any region of your screen *instantly*, even when your CPU is maxed out.

**[Download the latest release](https://github.com/RemusZapodeanu/QuickSnap/releases/latest)**

## Why it's an upgrade

- **Instant response.** The screens start dimming within 25 ms and ease to black, and the frozen frame is typically ready in 180-290 ms (the fade included), idle or under heavy CPU load.
- **Featherweight footprint.** About 4 MB of private memory while resident. The Snipping Tool used about 119 MB while open on the same PC.
- **Tiny, dependency-free binary.** One ~255 KB exe. No runtime, no installer, no Store, no bloat.
- **Zero idle overhead.** 0% CPU while it waits in the tray.
- **Built for load.** High process priority and power throttling disabled keep it snappy when everything else is fighting for the CPU.
- **Multi-monitor native.** Multithreaded, per-monitor capture with full DPI awareness.
- **Frictionless workflow.** Hotkey, drag, release, paste. No editor window in your way.
- **100% local.** No telemetry, no cloud, no account.

Figures measured on the author's PC (Ryzen 9 9950X, three monitors); yours will vary.

## What it does not do

It takes a region to the clipboard, and that is all. No editor or annotations, no window mode or delay timer, no text recognition, no video, and it does not save files. If you need those, keep the Snipping Tool.

## Usage

- **Ctrl+Alt+S** dims the screens, drag to select, release to copy to the clipboard.
- **Esc** or right click cancels.
- The tray menu toggles start with Windows.

The interface is in Romanian. On keyboard layouts where AltGr+S types a letter (Romanian Programmers types ș), the shortcut takes that key over.

## Build

64-bit Windows 10 (2004+) or 11. Needs the Visual Studio C++ tools and a Windows SDK.

```
build.cmd
```

Then run `QuickSnap.exe`. Autostart can also be set with `QuickSnap.exe --install` and removed with `--uninstall`.

## Tests

`python tests\e2e.py <output folder>` (needs Python 3.11+ and Pillow). It sends real key presses and covers all monitors while it runs, so leave the PC alone during the test.

Part of [RemeyTools](https://github.com/RemusZapodeanu/RemeyTools), together with [Searchy](https://github.com/RemusZapodeanu/Searchy) and [Vitals](https://github.com/RemusZapodeanu/Vitals).

made by Remey
