#!/usr/bin/env python3
"""Convert an X window dump (xwd -root) of a TrueColor screen of any depth (16, 15, 24/32 bits per pixel) to PNG, optionally cropped.
ffmpeg misreads 16-bit dumps; this reads the channel masks from the dump. Channels are expanded to 8 bits by repeating their top bits.

    python3 tools/xwd_to_png.py in.xwd out.png [x y w h] [--depth=15|16]

--depth gives the X server's real depth: Xvfb at depth 15 or 16 with Wine running writes dumps that claim depth 24 with 8-bit masks,
while each 3-byte pixel holds a 5-5-5 or 5-6-5 value.
"""
import struct, sys
import numpy as np
from PIL import Image


def main():
    depth_arg = next((int(a.split('=', 1)[1]) for a in sys.argv[1:] if a.startswith('--depth=')), None)
    sys.argv = [a for a in sys.argv if not a.startswith('--')]
    src, dst = sys.argv[1], sys.argv[2]
    data = open(src, 'rb').read()
    hdr = struct.unpack('>25I', data[:100])
    (header_size, version, fmt, depth, width, height, xoff, byte_order, unit, bit_order, pad, bpp, bpl, vclass,
     rmask, gmask, bmask, bits_rgb, cmap_entries, ncolors) = hdr[:20]
    off = header_size + ncolors * 12
    rows = np.frombuffer(data, dtype=np.uint8, count=bpl * height, offset=off).reshape(height, bpl)
    if bpp == 24:                                   # packed 3-byte pixels
        b = rows[:, :width * 3].reshape(height, width, 3).astype(np.uint32)
        px = (b[..., 2] << 16 | b[..., 1] << 8 | b[..., 0]) if not byte_order else (b[..., 0] << 16 | b[..., 1] << 8 | b[..., 2])
    else:
        dtype = np.dtype({8: np.uint8, 16: np.uint16, 32: np.uint32}[bpp]).newbyteorder('>' if byte_order else '<')
        px = rows[:, :width * bpp // 8].copy().view(dtype).reshape(height, width).astype(np.uint32)
    if depth_arg in (15, 16) and depth != depth_arg and not (px >> 16).any():
        rmask, gmask, bmask = (0x7C00, 0x03E0, 0x001F) if depth_arg == 15 else (0xF800, 0x07E0, 0x001F)
    out = np.zeros((height, width, 3), np.uint8)
    for c, mask in enumerate((rmask, gmask, bmask)):
        shift = (mask & -mask).bit_length() - 1; bits = bin(mask).count('1')
        v = (px & mask) >> shift
        v8 = v << (8 - bits) if bits <= 8 else v >> (bits - 8)
        if bits < 8: v8 |= v8 >> bits
        out[..., c] = v8.astype(np.uint8)
    if len(sys.argv) > 6:
        x, y, w, h = (int(a) for a in sys.argv[3:7]); out = out[y:y + h, x:x + w]
    Image.fromarray(out).save(dst)


if __name__ == '__main__':
    main()
