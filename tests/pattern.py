"""Covers every monitor with a known colour grid, so the tests never read the real desktop."""
import ctypes
import tkinter as tk

user32 = ctypes.windll.user32
user32.SetProcessDpiAwarenessContext(ctypes.c_void_p(-4))

TILE_W, TILE_H = 97, 89


def colour(i, j):
    return ((40 + i * 37) % 256, (90 + j * 53) % 256, (200 + i * 11 + j * 23) % 256)


if __name__ == "__main__":
    vx, vy, vw, vh = (user32.GetSystemMetrics(n) for n in (76, 77, 78, 79))
    root = tk.Tk()
    root.title("RemeySnapTestPattern")
    root.overrideredirect(True)
    root.maxsize(vw, vh)
    canvas = tk.Canvas(root, width=vw, height=vh, highlightthickness=0, bd=0)
    canvas.pack()
    for i in range(vw // TILE_W + 1):
        for j in range(vh // TILE_H + 1):
            canvas.create_rectangle(i * TILE_W, j * TILE_H, (i + 1) * TILE_W, (j + 1) * TILE_H,
                                    fill="#%02x%02x%02x" % colour(i, j), width=0)
    root.update()
    hwnd = user32.GetAncestor(canvas.winfo_id(), 2)
    user32.SetWindowPos(hwnd, ctypes.c_void_p(-1), vx, vy, vw, vh, 0x40)
    root.focus_force()
    root.update()
    print("ready", flush=True)
    root.mainloop()
