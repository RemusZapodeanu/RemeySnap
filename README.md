# RemeySnap

A tiny region-screenshot tool for Windows 10 (2004+) and 11, written in C++ with plain Win32.

- **Ctrl+Alt+S** dims the screens, drag to select, release to copy to the clipboard.
- **Esc** or right click cancels.
- Works across multiple monitors.
- Sits in the tray, uses no CPU while idle, and can start with Windows.

The interface is in Romanian.

## Build

Needs the Visual Studio C++ tools and a Windows SDK.

```
build.cmd
```

Then run `RemeySnap.exe`. Autostart can be toggled from the tray menu, or with `RemeySnap.exe --install` and `--uninstall`.

## Tests

`python tests\e2e.py <output folder>` (needs Pillow). It sends real key presses and covers all monitors while it runs, so leave the PC alone during the test.

made by Remey
