# RemeySnap

**The blazing-fast, ultra-lightweight alternative to the Windows Snipping Tool.**

RemeySnap is a hyper-optimized, native C++ / Win32 screenshot tool for Windows 10 (2004+) and 11, engineered to do one thing exceptionally well: grab any region of your screen *instantly*, even when your CPU is maxed out.

**[Download the latest release](https://github.com/RemusZapodeanu/RemeySnap/releases/latest)**

## Why switch from the Snipping Tool?

- **Instant response.** The screens dim in 8-25 ms, and the frozen frame is typically ready in 85-170 ms, idle or under heavy CPU load.
- **Featherweight footprint.** About 4 MB of private memory while resident. The Snipping Tool used about 119 MB while open on the same PC.
- **Tiny, dependency-free binary.** One ~255 KB exe. No runtime, no installer, no Store, no bloat.
- **Zero idle overhead.** 0% CPU while it waits in the tray.
- **Built for load.** High process priority and power throttling disabled keep it snappy when everything else is fighting for the CPU.
- **Multi-monitor native.** Multithreaded, per-monitor capture with full DPI awareness.
- **Frictionless workflow.** Hotkey, drag, release, paste. No editor window in your way.
- **100% local.** No telemetry, no cloud, no account.

Figures measured on the author's PC (Ryzen 9 9950X, three monitors); yours will vary.

## Usage

- **Ctrl+Alt+S** dims the screens, drag to select, release to copy to the clipboard.
- **Esc** or right click cancels.
- The tray menu toggles start with Windows.

The interface is in Romanian.

## Build

Needs the Visual Studio C++ tools and a Windows SDK.

```
build.cmd
```

Then run `RemeySnap.exe`. Autostart can also be set with `RemeySnap.exe --install` and removed with `--uninstall`.

## Tests

`python tests\e2e.py <output folder>` (needs Pillow). It sends real key presses and covers all monitors while it runs, so leave the PC alone during the test.

made by Remey
