"""The HOME Menu banner.

    python tools/make_banner.py game/files/opening.bnr build/banner.bnr

makes it from the banner of the Wii channel on your disc: its logo and the first
seconds of its sound. build.bat does this, and "make cia" uses it if it is there. Like
all that comes from the disc, it stays on your computer.

    python tools/make_banner.py [in.png [out.bnr]]        needs: pip install pillow

makes assets/banner.bnr, without sound, from assets/banner.png (256x128): it is
committed, for when there is no extracted disc.

The banner is a CBMD: an LZ11 compressed CGFX (a flat card with the picture as
its RGBA4444 texture) and a CWAV.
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


def texture(px, dither):
    """RGBA4444 in 8x8 Morton tiles, with ordered dithering against banding or
    each texel to the nearest color. px[x, y] is (r, g, b, a)."""
    bayer = (0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5)
    out = bytearray(W * H * 2)
    for y in range(H):
        for x in range(W):
            t = (bayer[(y & 3) * 4 + (x & 3)] + 0.5) / 16 if dither else 0.5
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


def cwav(channels, rate):
    """A PCM16 CWAV of one or two channels, each the bytes of its samples."""
    n, size = len(channels), len(channels[0]) + 31 & ~31
    head, info, block = 0x40, 0x3C + 28 * (n - 1) + 31 & ~31, 0x20 + size * n
    out = struct.pack("<4sHHIIHH", b"CWAV", 0xFEFF, head, 0x02010000, head + info + block, 2, 0)
    out += struct.pack("<HHII", 0x7000, 0, head, info) + struct.pack("<HHII", 0x7001, 0, head + info, block)
    out = out.ljust(head, b"\0")
    out += struct.pack("<4sIBBHIIIII", b"INFO", info, 1, 0, 0, rate, 0, len(channels[0]) // 2, 0, n)
    for c in range(n):
        out += struct.pack("<HHI", 0x7100, 0, 4 + 8 * n + 20 * c)
    for c in range(n):
        out += struct.pack("<HHIHHII", 0x1F00, 0, 0x18 + size * c, 0, 0, 0xFFFFFFFF, 0)
    out = out.ljust(head + info, b"\0")
    out += struct.pack("<4sI", b"DATA", block).ljust(0x20, b"\0")
    return out + b"".join(c.ljust(size, b"\0") for c in channels)


# ------------------------------------------------- the banner of the Wii channel

def u8_files(b):
    """{path: bytes} of a U8 archive."""
    root, = struct.unpack_from(">I", b, 4)
    n, = struct.unpack_from(">I", b, root + 8)
    names, out, inside = root + 12 * n, {}, [(n, "")]
    for i in range(1, n):
        name, at, size = struct.unpack_from(">III", b, root + 12 * i)
        while i >= inside[-1][0]:
            inside.pop()
        start = names + (name & 0xFFFFFF)
        path = inside[-1][1] + b[start:b.index(b"\0", start)].decode("ascii")
        if name >> 24:
            inside.append((size, path + "/"))
        else:
            out[path] = b[at:at + size]
    return out


def unpack(b):
    """Without the IMD5 header, and LZ77 decompressed."""
    b = b[0x20:] if b[:4] == b"IMD5" else b
    if b[:4] != b"LZ77":
        return b
    n, i, out = int.from_bytes(b[5:8], "little"), 8, bytearray()
    while len(out) < n:
        flags = b[i]
        i += 1
        for bit in range(8):
            if len(out) >= n:
                break
            if flags & 0x80 >> bit:
                v = b[i] << 8 | b[i + 1]
                i += 2
                for _ in range((v >> 12) + 3):
                    out.append(out[-(v & 0xFFF) - 1])
            else:
                out.append(b[i])
                i += 1
    return bytes(out)


def tpl_rgb5a3(b):
    """(width, height, {(x, y): (r, g, b, a)}) of a TPL with one RGB5A3 picture."""
    at, = struct.unpack_from(">I", b, struct.unpack_from(">I", b, 8)[0])
    h, w, fmt, data = struct.unpack_from(">HHII", b, at)
    if fmt != 5:
        sys.exit(f"the logo has the texture format {fmt}, not RGB5A3")
    px, across = {}, w + 3 >> 2
    for y in range(h):
        for x in range(w):
            v, = struct.unpack_from(">H", b, data + ((y >> 2) * across + (x >> 2) << 5) + ((y & 3) * 4 + (x & 3)) * 2)
            if v & 0x8000:
                px[x, y] = tuple((v >> k & 31) * 255 // 31 for k in (10, 5, 0)) + (255,)
            else:
                px[x, y] = tuple((v >> k & 15) * 17 for k in (8, 4, 0)) + ((v >> 12) * 255 // 7,)
    return w, h, px


def fit(w, h, px):
    """The picture as large as the card allows, in its middle: each texel is the
    mean of what it covers, by alpha, so nothing bleeds in at the edges."""
    k = max(w / (W - 4), h / (H - 4))
    left, top = (W - w / k) / 2, (H - h / k) / 2
    def cover(i, start, n):
        a, b = (i - start) * k, (i + 1 - start) * k
        return [(j, min(b, j + 1) - max(a, j)) for j in range(max(0, int(a)), min(n, int(b) + 1))
                if min(b, j + 1) > max(a, j)]
    rows, cols, out = [cover(y, top, h) for y in range(H)], [cover(x, left, w) for x in range(W)], {}
    for y in range(H):
        for x in range(W):
            sums = [0.0] * 4
            for j, wy in rows[y]:
                for i, wx in cols[x]:
                    p = px[i, j]
                    a = p[3] * wx * wy
                    sums[3] += a
                    for c in range(3):
                        sums[c] += p[c] * a
            a = sums[3]
            out[x, y] = tuple(int(v / a + 0.5) for v in sums[:3]) + (min(255, int(a / (k * k) + 0.5)),) if a else (0, 0, 0, 0)
    return out


def bns(b, seconds, fade=0.4):
    """(channels, rate): the first seconds of a BNS, the sound of a Wii channel
    (DSP ADPCM), as PCM16 with a fade at the end."""
    info, _, data, _ = (v + 8 for v in struct.unpack_from(">IIII", b, 16))
    codec, _, n, _, rate = struct.unpack_from(">BBBBH", b, info)
    total, table = struct.unpack_from(">II", b, info + 12)
    if codec:
        sys.exit(f"the sound of the channel has the codec {codec}, not DSP ADPCM")
    count = min(total, int(seconds * rate))
    fades, channels = min(count, int(fade * rate)), []
    for c in range(n):
        at, coef, _ = struct.unpack_from(">III", b, info + struct.unpack_from(">I", b, info + table + 4 * c)[0])
        coefs = struct.unpack_from(">16h", b, info + coef)
        at += data
        y1, y2, out = 0, 0, []
        while len(out) < count:
            head = b[at]
            c1, c2, scale = coefs[(head >> 4) * 2], coefs[(head >> 4) * 2 + 1], 1 << (head & 15)
            for i in range(14):
                v = b[at + 1 + (i >> 1)] >> (0 if i & 1 else 4) & 15
                v = (v - 16 if v > 7 else v) * scale
                y1, y2 = max(-32768, min(32767, (v << 11) + 1024 + c1 * y1 + c2 * y2 >> 11)), y1
                out.append(y1)
            at += 8
        out = [v if count - i >= fades else v * (count - i) // fades for i, v in enumerate(out[:count])]
        channels.append(struct.pack(f"<{count}h", *out))
    return channels, rate


def from_channel(src):
    """(picture, sound) of the opening.bnr of the disc."""
    with open(src, "rb") as f:
        b = f.read()
    top = u8_files(b[b.index(b"\x55\xAA\x38\x2D"):])
    pictures = u8_files(unpack(top["meta/banner.bin"]))
    logo = next((v for k, v in pictures.items() if "title_logo" in k.lower()), None)
    if logo is None:
        sys.exit(f"{src}: no logo in it")
    # the HOME Menu plays three seconds at most
    return fit(*tpl_rgb5a3(logo)), cwav(*bns(unpack(top["meta/sound.bin"]), 3))


def from_png(src):
    from PIL import Image
    img = Image.open(src).convert("RGBA")
    if img.size != (W, H):
        sys.exit(f"{src} is {img.width}x{img.height}, it must be {W}x{H}")
    return img.load(), cwav([bytes(6400)], 32000)


def main():
    assets = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "assets")
    src = sys.argv[1] if len(sys.argv) > 1 else os.path.join(assets, "banner.png")
    dst = sys.argv[2] if len(sys.argv) > 2 else os.path.join(assets, "banner.bnr")
    channel = src.endswith(".bnr")
    picture, wav = from_channel(src) if channel else from_png(src)
    card = lz11(CGFX_HEADER + texture(picture, not channel))     # the logo has plain colors
    start = 0x88
    sound = start + len(card) + 15 & ~15
    out = struct.pack("<4sII", b"CBMD", 0, start).ljust(0x84, b"\0") + struct.pack("<I", sound)
    with open(dst, "wb") as f:
        f.write((out + card).ljust(sound, b"\0") + wav)
    print(f"{os.path.normpath(dst)}: {os.path.getsize(dst)} bytes")


if __name__ == "__main__":
    main()
