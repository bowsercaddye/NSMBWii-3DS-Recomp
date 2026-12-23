"""Draws the port's own pictures into runtime/src/port_art.h:

- the text shown while the game loads (edit LINES to change it);
- the 3DS buttons that take the place of the Wii Remote's in the game's text.

    python tools/make_port_art.py [preview.png]          needs: pip install pillow

port_art.h is committed, so this is only needed after changing something here.
"""
import os
import sys
from PIL import Image, ImageDraw, ImageFont

LINES = [  # text, size, y of its middle, shade
    ("New Super Mario Bros. Wii", 25, 84, 255),
    ("for Nintendo 3DS", 15, 108, 150),
    ("by cadster/bowsercaddy", 19, 144, 255),
    ("and spa", 19, 166, 255),
    ("Loading...", 12, 218, 110),
]
# cell of the game's picture font -> what is drawn there
BUTTONS = [
    (2, "X", (52, 110, 214)),      # A: the map's view
    (5, "START", (24, 26, 32)),    # +
    (6, "SELECT", (24, 26, 32)),   # -
    (7, "Y", (32, 150, 70)),       # 1
    (8, "A", (208, 44, 52)),       # 2
]
SS = 8


def font(size):
    for name in ("arialbd.ttf", "DejaVuSans-Bold.ttf", "Arial Bold.ttf"):
        try:
            return ImageFont.truetype(name, size)
        except OSError:
            pass
    sys.exit("no bold font found")


def splash():
    im = Image.new("L", (400 * 4, 240 * 4))
    d = ImageDraw.Draw(im)
    for text, size, y, shade in LINES:
        d.text((800, y * 4), text, font=font(size * 4), fill=shade, anchor="mm")
    return im.resize((400, 240), Image.LANCZOS)


def button(label, color):
    im = Image.new("RGBA", (32 * SS, 32 * SS))
    d = ImageDraw.Draw(im)
    if len(label) == 1:
        d.ellipse((2 * SS, 2 * SS, 30 * SS, 30 * SS), fill=(0, 0, 0, 255))
        d.ellipse((4 * SS, 4 * SS, 28 * SS, 28 * SS), fill=color + (255,))
        light = tuple(min(255, c + 50) for c in color)
        d.chord((6 * SS, 5 * SS, 26 * SS, 23 * SS), 180, 360, fill=light + (255,))
        d.text((16 * SS, 16 * SS), label, font=font(20 * SS), fill="white", anchor="mm")
    else:
        # the game shows these some 14 pixels wide: two rows of three letters
        # can still be read, one row of six cannot
        d.rounded_rectangle((0, SS, 32 * SS - 1, 31 * SS), 5 * SS, fill=color + (255,))
        for row, part in enumerate((label[:3], label[3:])):
            t = Image.new("L", (400, 160))
            ImageDraw.Draw(t).text((0, 0), part, font=font(80), fill=255)
            t = t.crop(t.getbbox())
            t = t.resize((len(part) * 9 * SS + SS, 12 * SS), Image.LANCZOS)
            im.paste("white", (16 * SS - t.width // 2, (3 + 14 * row) * SS), t)
    # premultiplied, so that the transparent surroundings do not bleed in
    return im.convert("RGBa").resize((32, 32), Image.BOX).convert("RGBA")


def rgb5a3(p):
    r, g, b, a = p
    if a >= 240:
        return 0x8000 | (r >> 3) << 10 | (g >> 3) << 5 | b >> 3
    return (a >> 5) << 12 | (r >> 4) << 8 | (g >> 4) << 4 | b >> 4


def rows(values, per, fmt):
    return "".join("    " + "".join(fmt % v for v in values[i:i + per]) + "\n" for i in range(0, len(values), per))


s = splash()
px = s.tobytes()
used = [y for y in range(240) if any(px[y * 400:y * 400 + 400])]
y0, y1 = used[0], used[-1] + 1
data = [(px[i] >> 4) << 4 | px[i + 1] >> 4 for i in range(y0 * 400, y1 * 400, 2)]
out = ["/* Written by tools/make_port_art.py: change that, not this. */\n"]
out.append("#define SPLASH_Y %d\n#define SPLASH_H %d\n" % (y0, y1 - y0))
out.append("/* 400 pixels a row, 4 bits each, the left one in the high bits */\n")
out.append("static const uint8_t s_splash[SPLASH_H * 200] = {\n" + rows(data, 32, "%d,") + "};\n")
pics = [button(label, color) for _, label, color in BUTTONS]
out.append("#define NBUTTONS %d\n" % len(BUTTONS))
out.append("static const uint8_t s_button_cell[NBUTTONS] = {%s};\n" % ", ".join(str(b[0]) for b in BUTTONS))
out.append("/* 32x32, RGB5A3 */\nstatic const uint16_t s_button_pic[NBUTTONS][1024] = {\n")
for p in pics:
    v = [rgb5a3(p.getpixel((i % 32, i // 32))) for i in range(1024)]
    out.append("{\n" + rows(v, 16, "0x%04X,") + "},\n")
out.append("};\n")
path = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "runtime", "src", "port_art.h")
with open(path, "w", newline="\n") as f:
    f.write("".join(out))
if len(sys.argv) > 1:
    v = Image.new("RGB", (400, 280), (70, 120, 90))
    v.paste(s, (0, 0))
    for i, p in enumerate(pics):
        v.paste(p, (20 + 40 * i, 244), p)
        q = p.resize((20, 20), Image.BILINEAR)
        v.paste(q, (240 + 30 * i, 250), q)
    v.resize((1200, 840), Image.NEAREST).save(sys.argv[1])
