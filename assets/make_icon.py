"""Builds app.ico from icon-source.webp: crops the rounded square and makes the outside transparent."""
import os
from PIL import Image, ImageDraw, ImageFilter

HERE = os.path.dirname(os.path.abspath(__file__))
SIZES = [16, 20, 24, 32, 40, 48, 64, 128, 256]


def is_border(p):
    r, g, b = p
    return b > 170 and r < 90 and g > 100


def find_square(im):
    """Outer bounds of the bright blue border, measured on the middle row and column."""
    w, h = im.size
    px = im.load()
    xs = [x for x in range(w) if is_border(px[x, h // 2])]
    ys = [y for y in range(h) if is_border(px[w // 2, y])]
    return xs[0], ys[0], xs[-1] + 1, ys[-1] + 1


def main():
    src = Image.open(os.path.join(HERE, "icon-source.webp")).convert("RGB")
    box = find_square(src)
    tile = src.crop(box).convert("RGBA")
    w, h = tile.size

    # Anti-aliased rounded-corner mask (drawn 4x larger, then scaled down).
    radius = round(w * 0.262)
    big = Image.new("L", (w * 4, h * 4), 0)
    ImageDraw.Draw(big).rounded_rectangle((2, 2, w * 4 - 3, h * 4 - 3), radius * 4, fill=255)
    tile.putalpha(big.resize((w, h), Image.LANCZOS))

    side = max(w, h)
    canvas = Image.new("RGBA", (side, side), (0, 0, 0, 0))
    canvas.paste(tile, ((side - w) // 2, (side - h) // 2))

    frames = []
    for s in SIZES:
        f = canvas.resize((s, s), Image.LANCZOS)
        if s <= 48:
            alpha = f.getchannel("A")
            f = f.filter(ImageFilter.UnsharpMask(radius=0.6, percent=90, threshold=1))
            f.putalpha(alpha)
        frames.append(f)

    frames[-1].save(os.path.join(HERE, "app.ico"), format="ICO",
                    sizes=[(s, s) for s in SIZES], append_images=frames[:-1])

    # Contact sheet for a visual check.
    sheet = Image.new("RGBA", (sum(SIZES) + 8 * len(SIZES) + 8, 272), (235, 235, 235, 255))
    x = 8
    for f in frames:
        sheet.alpha_composite(f, (x, 8))
        x += f.width + 8
    sheet.save(os.path.join(HERE, "icon-preview.png"))
    print("crop box", box, "size", (w, h))


if __name__ == "__main__":
    main()
