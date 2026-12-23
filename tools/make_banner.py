"""assets/banner.png (256x128) -> assets/banner.bnr, the HOME Menu banner.

    python tools/make_banner.py [in.png [out.bnr]]        needs: pip install pillow

banner.bnr is committed, so this is only needed after changing the picture.
The banner is a CBMD: an LZ11 compressed CGFX (a flat card with the picture as
its RGBA4444 texture) and a CWAV, which is silence here.
"""
# The CGFX header and the layouts come from bannertool:
#
# Copyright (C) 2015-2017 Steveice10
# Copyright (C) 2024-2026 carstene1ns
#
# Permission is hereby granted, free of charge, to any person obtaining a copy of this
# software and associated documentation files (the "Software"), to deal in the Software
# without restriction, including without limitation the rights to use, copy, modify,
# merge, publish, distribute, sublicense, and/or sell copies of the Software, and to
# permit persons to whom the Software is furnished to do so, subject to the following
# conditions:
#
# The above copyright notice and this permission notice shall be included in all copies or
# substantial portions of the Software.
#
# THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED,
# INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR
# PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE
# LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT
# OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR
# OTHER DEALINGS IN THE SOFTWARE.
import base64
import os
import struct
import sys
import zlib

W, H = 256, 128
CGFX_HEADER = zlib.decompress(base64.b64decode("""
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
"""))


def texture(img):
    """RGBA4444 in 8x8 Morton tiles, with ordered dithering against banding."""
    bayer = (0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5)
    px, out = img.load(), bytearray(W * H * 2)
    for y in range(H):
        for x in range(W):
            t = (bayer[(y & 3) * 4 + (x & 3)] + 0.5) / 16
            r, g, b, a = (min(15, int(v / 17 + t)) if v < 255 else 15 for v in px[x, y])
            i = ((y >> 3) * (W >> 3) + (x >> 3)) << 6
            for k in range(3):
                i |= (x >> k & 1) << 2 * k | (y >> k & 1) << 2 * k + 1
            struct.pack_into("<H", out, i * 2, r << 12 | g << 8 | b << 4 | a)
    return bytes(out)


def lz11(data):
    out, i, n = bytearray(struct.pack("<I", len(data) << 8 | 0x11)), 0, len(data)
    seen = {}                       # 3 bytes -> where they were
    def note(p):
        seen.setdefault(data[p:p + 3], []).append(p)
    while i < n:
        flag_at = len(out)
        out.append(0)
        for bit in range(8):
            if i >= n:
                break
            best = dist = 0
            for p in reversed(seen.get(data[i:i + 3], ())[-64:]):
                if i - p > 0x1000:
                    break
                k = 3
                while k < 0x110 and i + k < n and data[p + k] == data[i + k]:
                    k += 1
                if k > best and i + 3 <= n and p + 1 < i:       # as bannertool: never distance 1
                    best, dist = k, i - p
            if best < 3:
                out.append(data[i])
                best = 1
            else:
                out[flag_at] |= 0x80 >> bit
                d = dist - 1
                if best > 0x10:
                    v = best - 0x11
                    out += bytes((v >> 4, (v & 15) << 4 | d >> 8, d & 255))
                else:
                    out += bytes((best - 1 << 4 | d >> 8, d & 255))
            for p in range(i, i + best):
                note(p)
            i += best
    return bytes(out) + bytes(-len(out) % 4)


def silence(rate=32000, frames=3200):
    """A mono PCM16 CWAV."""
    data = bytes(frames * 2)
    head, info, block = 0x40, 0x40, 0x20 + len(data)
    out = struct.pack("<4sHHIIHH", b"CWAV", 0xFEFF, head, 0x02010000, head + info + block, 2, 0)
    out += struct.pack("<HHII", 0x7000, 0, head, info) + struct.pack("<HHII", 0x7001, 0, head + info, block)
    out = out.ljust(head, b"\0")
    out += struct.pack("<4sIBBHIIIII", b"INFO", info, 1, 0, 0, rate, 0, frames, 0, 1)
    out += struct.pack("<HHI", 0x7100, 0, 12)
    out += struct.pack("<HHIHHII", 0x1F00, 0, 0x18, 0, 0, 0xFFFFFFFF, 0)
    out = out.ljust(head + info, b"\0")
    return out + struct.pack("<4sI", b"DATA", block).ljust(0x20, b"\0") + data


def main():
    from PIL import Image
    assets = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "assets")
    src = sys.argv[1] if len(sys.argv) > 1 else os.path.join(assets, "banner.png")
    dst = sys.argv[2] if len(sys.argv) > 2 else os.path.join(assets, "banner.bnr")
    img = Image.open(src).convert("RGBA")
    if img.size != (W, H):
        sys.exit(f"{src} is {img.width}x{img.height}, it must be {W}x{H}")
    card = lz11(CGFX_HEADER + texture(img))
    start = 0x88
    sound = start + len(card) + 15 & ~15
    out = struct.pack("<4sII", b"CBMD", 0, start).ljust(0x84, b"\0") + struct.pack("<I", sound)
    with open(dst, "wb") as f:
        f.write((out + card).ljust(sound, b"\0") + silence())
    print(f"{os.path.normpath(dst)}: {os.path.getsize(dst)} bytes")


if __name__ == "__main__":
    main()
