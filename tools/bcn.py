#!/usr/bin/env python3
"""Minimal block-compression encoder (numpy) and DDS writer for the materials layer's normal maps (DXT5nm layout).

  dxt5nm_blocks(x8, y8)          -> bytes   normal x in the alpha block, y in the colour block's green channel
  dxt5nm_rgb_blocks(x8, y8, z8)  -> bytes   the same, plus the full normal in red/green/blue (green and indices unchanged)
  dxt5nm_decode(data, h, w)      -> (x, y)  reference decoder (tests, previews);  rgb_decode(data, h, w) -> RGB
  write_dds(path, w, h, mips)               legacy-header DXT5 DDS (the only block formats UCC 469e's importer takes are DXT1/3/5)

Why: UCC imports a true-colour PNG as an 8-bit palettised texture whose palette is quantised to 5-6-5 levels, so a normal map's
x could only change in steps of 8/127 (about 3.6 degrees): smooth relief became stair steps. DXT5's alpha block keeps two 8-bit
endpoints and 8 interpolated levels per 4x4 block (x keeps nearly full 8-bit precision), and green has 6-bit endpoints with 4
levels. Same size as the palettised map (1 byte per texel). The shader reads the normal as .a (x) and .g (y).
Flat: x = 128 is exact in the alpha block; y is stored around Y_FLAT = 130 (the 6-bit value 32 expanded to 8 bits), so a
flat block decodes to exactly (128, 130), which the shader takes as its zero (BUMP_FLAT_RG).
"""
import struct
import numpy as np

Y_FLAT = 130


def _blockify(a):
    h, w = a.shape
    return a.reshape(h // 4, 4, w // 4, 4).transpose(0, 2, 1, 3).reshape(-1, 16)


def _unblockify(b, h, w):
    return b.reshape(h // 4, w // 4, 4, 4).transpose(0, 2, 1, 3).reshape(h, w)


def _pack_bits(idx, bits_per):
    out = np.zeros(len(idx), dtype=np.uint64)
    for t in range(16): out |= idx[:, t].astype(np.uint64) << np.uint64(bits_per * t)
    return out


def alpha_blocks(a):
    """(N, 8) uint8 BC4/DXT5-alpha blocks for one channel; endpoints = block max/min (8-level mode), nearest level."""
    b = _blockify(np.asarray(a, dtype=np.int32))
    a0 = b.max(1); a1 = b.min(1)
    eq = a0 == a1                                       # 8-level mode needs a0 > a1: widen by one (index 0 still decodes a0 exactly)
    a1 = np.where(eq & (a0 > 0), a0 - 1, a1); a0 = np.where(eq & (a0 == 0), 1, a0)
    lv = np.zeros((len(b), 8)); lv[:, 0] = a0; lv[:, 1] = a1
    for i in range(2, 8): lv[:, i] = ((8 - i) * a0 + (i - 1) * a1) / 7.0
    idx = np.abs(b[:, :, None] - lv[:, None, :]).argmin(2)
    bits = _pack_bits(idx, 3)
    out = np.zeros((len(b), 8), dtype=np.uint8); out[:, 0] = a0; out[:, 1] = a1
    for k in range(6): out[:, 2 + k] = ((bits >> np.uint64(8 * k)) & np.uint64(0xFF)).astype(np.uint8)
    return out


def _g6(v): return (v << 2) | (v >> 4)


def _green_fit(g):
    """Endpoint pair (6-bit) and 2-bit indices for one channel in a DXT colour block's green: a small search around the block's
    max/min, minimising squared error over the 4-level palette (DXT5 colour blocks are always 4-level)."""
    b = _blockify(np.asarray(g, dtype=np.int32)).astype(np.float64)
    hi = np.round(b.max(1) * 63 / 255).astype(np.int32); lo = np.round(b.min(1) * 63 / 255).astype(np.int32)
    best = None
    for dh in (-1, 0, 1):
        for dl in (-1, 0, 1):
            c0 = np.clip(hi + dh, 0, 63); c1 = np.clip(lo + dl, 0, 63); c1 = np.minimum(c1, c0)
            e0 = _g6(c0).astype(np.float64); e1 = _g6(c1).astype(np.float64)
            lv = np.stack([e0, e1, (2 * e0 + e1) / 3, (e0 + 2 * e1) / 3], 1)
            d = np.abs(b[:, :, None] - lv[:, None, :]); idx = d.argmin(2); err = (np.take_along_axis(d, idx[:, :, None], 2)[..., 0] ** 2).sum(1)
            if best is None: best = [err, c0, c1, idx]
            else:
                m = err < best[0]
                best[0] = np.where(m, err, best[0]); best[1] = np.where(m, c0, best[1]); best[2] = np.where(m, c1, best[2]); best[3] = np.where(m[:, None], idx, best[3])
    return best[1], best[2], best[3]


def _colour_block(w0, w1, idx):
    out = np.zeros((len(idx), 8), dtype=np.uint8)
    out[:, 0] = w0 & 0xFF; out[:, 1] = w0 >> 8; out[:, 2] = w1 & 0xFF; out[:, 3] = w1 >> 8
    bits = _pack_bits(idx, 2)
    for k in range(4): out[:, 4 + k] = ((bits >> np.uint64(8 * k)) & np.uint64(0xFF)).astype(np.uint8)
    return out


def green_blocks(g):
    """(N, 8) uint8 DXT colour blocks carrying one channel in green (red = blue = 0)."""
    c0, c1, idx = _green_fit(g)
    return _colour_block((c0 << 5).astype(np.uint16), (c1 << 5).astype(np.uint16), idx)


def _g5(v): return (v << 3) | (v >> 2)


def _fit5(v, idx):
    """5-bit endpoints (e0, e1) for one channel given fixed 2-bit indices (weights of e0: 1, 0, 2/3, 1/3): least squares."""
    w = np.array([1.0, 0.0, 2 / 3, 1 / 3])[idx]; u = 1 - w
    a, b, c = (w * w).sum(1), (w * u).sum(1), (u * u).sum(1); p, q = (w * v).sum(1), (u * v).sum(1)
    det = a * c - b * b; ok = det > 1e-9; m = v.mean(1)
    e0 = np.where(ok, (c * p - b * q) / np.where(ok, det, 1), m); e1 = np.where(ok, (a * q - b * p) / np.where(ok, det, 1), m)
    return (np.clip(np.round(e0 * 31 / 255), 0, 31).astype(np.int32), np.clip(np.round(e1 * 31 / 255), 0, 31).astype(np.int32))


def rgb_green_blocks(r, g, b):
    """(N, 8) DXT colour blocks whose green and indices are exactly green_blocks(g) (so readers of .g see the DXT5nm values
    unchanged) with red and blue fitted to those indices: a full RGB normal for readers of .rgb (stock XOpenGL)."""
    c0, c1, idx = _green_fit(g)
    r0, r1 = _fit5(_blockify(np.asarray(r, np.int32)).astype(np.float64), idx)
    b0, b1 = _fit5(_blockify(np.asarray(b, np.int32)).astype(np.float64), idx)
    w0 = (r0 << 11) | (c0 << 5) | b0; w1 = (r1 << 11) | (c1 << 5) | b1
    sw = w0 < w1                                        # 4-level mode needs w0 > w1 (red decides the order): swap, remap indices
    w0, w1 = np.where(sw, w1, w0), np.where(sw, w0, w1)
    idx = np.where(sw[:, None], np.array([1, 0, 3, 2])[idx], idx)
    idx = np.where((w0 == w1)[:, None], 0, idx)        # equal endpoints = 3-level mode; index 0 decodes them exactly
    return _colour_block(w0.astype(np.uint16), w1.astype(np.uint16), idx)


def dxt5nm_rgb_blocks(x8, y8, z8):
    """DXT5 that is both DXT5nm (x in alpha, y in green) and an RGB normal map (x, y, z in red, green, blue)."""
    return np.concatenate([alpha_blocks(x8), rgb_green_blocks(x8, y8, z8)], axis=1).tobytes()


def rgb_decode(data, h, w):
    """Reference decoder of the colour blocks' RGB (DXT1 colour part of DXT5 blocks): (H, W, 3) float 0..255."""
    blk = np.frombuffer(data, dtype=np.uint8).reshape(-1, 16)
    w0 = blk[:, 8].astype(np.int32) | (blk[:, 9].astype(np.int32) << 8); w1 = blk[:, 10].astype(np.int32) | (blk[:, 11].astype(np.int32) << 8)
    def ep(w): return np.stack([_g5((w >> 11) & 31), _g6((w >> 5) & 63), _g5(w & 31)], 1).astype(np.float64)
    e0, e1 = ep(w0), ep(w1); four = (w0 > w1)[:, None]
    l2 = np.where(four, (2 * e0 + e1) / 3, (e0 + e1) / 2); l3 = np.where(four, (e0 + 2 * e1) / 3, 0)
    pal = np.stack([e0, e1, l2, l3], 1)
    cb = blk[:, 12].astype(np.uint32) | (blk[:, 13].astype(np.uint32) << 8) | (blk[:, 14].astype(np.uint32) << 16) | (blk[:, 15].astype(np.uint32) << 24)
    gi = np.stack([((cb >> (2 * t)) & 3).astype(np.int64) for t in range(16)], 1)
    px = np.take_along_axis(pal, gi[:, :, None].repeat(3, 2), 1)
    return np.stack([_unblockify(px[..., c], h, w) for c in range(3)], -1)


def dxt5nm_blocks(x8, y8):
    return np.concatenate([alpha_blocks(x8), green_blocks(y8)], axis=1).tobytes()


def dxt5nm_decode(data, h, w):
    blk = np.frombuffer(data, dtype=np.uint8).reshape(-1, 16)
    a0 = blk[:, 0].astype(np.float64); a1 = blk[:, 1].astype(np.float64)
    ab = np.zeros(len(blk), dtype=np.uint64)
    for k in range(6): ab |= blk[:, 2 + k].astype(np.uint64) << np.uint64(8 * k)
    lv = np.zeros((len(blk), 8)); lv[:, 0] = a0; lv[:, 1] = a1; hi = a0 > a1
    for i in range(2, 8): lv[:, i] = np.where(hi, ((8 - i) * a0 + (i - 1) * a1) / 7.0, 0)
    for i in range(2, 6): lv[:, i] = np.where(hi, lv[:, i], ((6 - i) * a0 + (i - 1) * a1) / 5.0)
    lv[:, 6] = np.where(hi, lv[:, 6], 0); lv[:, 7] = np.where(hi, lv[:, 7], 255)
    ai = np.stack([((ab >> np.uint64(3 * t)) & np.uint64(7)).astype(np.int64) for t in range(16)], 1)
    x = np.take_along_axis(lv, ai, 1)
    w0 = blk[:, 8].astype(np.int32) | (blk[:, 9].astype(np.int32) << 8); w1 = blk[:, 10].astype(np.int32) | (blk[:, 11].astype(np.int32) << 8)
    e0 = _g6((w0 >> 5) & 63).astype(np.float64); e1 = _g6((w1 >> 5) & 63).astype(np.float64)
    gl = np.stack([e0, e1, (2 * e0 + e1) / 3, (e0 + 2 * e1) / 3], 1)
    cb = blk[:, 12].astype(np.uint32) | (blk[:, 13].astype(np.uint32) << 8) | (blk[:, 14].astype(np.uint32) << 16) | (blk[:, 15].astype(np.uint32) << 24)
    gi = np.stack([((cb >> (2 * t)) & 3).astype(np.int64) for t in range(16)], 1)
    y = np.take_along_axis(gl, gi, 1)
    return _unblockify(x, h, w), _unblockify(y, h, w)


def write_dds(path, w, h, mips):
    DDSD = 0x1 | 0x2 | 0x4 | 0x1000 | 0x80000 | (0x20000 if len(mips) > 1 else 0)    # CAPS HEIGHT WIDTH PIXELFORMAT LINEARSIZE [MIPMAPCOUNT]
    caps = 0x1000 | ((0x8 | 0x400000) if len(mips) > 1 else 0)                          # TEXTURE [COMPLEX MIPMAP]
    hdr = struct.pack("<4sIIIIIII44x", b"DDS ", 124, DDSD, h, w, len(mips[0]), 0, len(mips))
    pf = struct.pack("<II4sIIIII", 32, 0x4, b"DXT5", 0, 0, 0, 0, 0)
    tail = struct.pack("<IIIII", caps, 0, 0, 0, 0)
    with open(path, "wb") as f:
        f.write(hdr + pf + tail)
        for m in mips: f.write(m)


def normal_mips(nx, ny, min_size=4, rgb=False):
    """Mip chain for a normal map given as float tilt arrays (x, y in -1..1, H x W powers of two >= 4): box-filtered x/y
    (shorter normals at distance = less relief, which is what you want against shimmer), each level DXT5nm-encoded.
    rgb: also the full normal in the colour block's red/green/blue (dxt5nm_rgb_blocks), for renderers that read .rgb."""
    out = []
    while True:
        x8 = np.clip(np.round(128 + nx * 127), 0, 255).astype(np.uint8)
        y8 = np.clip(np.round(Y_FLAT + ny * 127), 0, 255).astype(np.uint8)
        if rgb:
            z8 = np.clip(np.round(128 + np.sqrt(np.maximum(1 - nx * nx - ny * ny, 0)) * 127), 0, 255).astype(np.uint8)
            out.append(dxt5nm_rgb_blocks(x8, y8, z8))
        else:
            out.append(dxt5nm_blocks(x8, y8))
        if min(nx.shape) <= min_size: return out
        nx = nx.reshape(nx.shape[0] // 2, 2, nx.shape[1] // 2, 2).mean((1, 3)); ny = ny.reshape(ny.shape[0] // 2, 2, ny.shape[1] // 2, 2).mean((1, 3))


if __name__ == "__main__":      # self-test: error on a smooth field, exact flat
    yy, xx = np.mgrid[0:64, 0:64]
    x = (128 + 60 * np.sin(xx / 10.0) * np.cos(yy / 13.0)).astype(np.uint8); y = (130 + 50 * np.cos(xx / 7.0 + yy / 9.0)).astype(np.uint8)
    dx, dy = dxt5nm_decode(dxt5nm_blocks(x, y), 64, 64)
    print("smooth field: max |err| x %.2f  y %.2f   mean |err| x %.2f  y %.2f" % (np.abs(dx - x).max(), np.abs(dy - y).max(), np.abs(dx - x).mean(), np.abs(dy - y).mean()))
    f = np.full((16, 16), 128, np.uint8); g = np.full((16, 16), Y_FLAT, np.uint8)
    fx, fy = dxt5nm_decode(dxt5nm_blocks(f, g), 16, 16)
    print("flat decodes to", np.unique(fx), np.unique(fy))
    nx = np.sin(xx / 10.0) * np.cos(yy / 13.0) * 0.45; ny = np.cos(xx / 7.0 + yy / 9.0) * 0.4
    m = normal_mips(nx, ny, rgb=True)[0]; m0 = normal_mips(nx, ny)[0]
    ax, ay = dxt5nm_decode(m, 64, 64); bx, by = dxt5nm_decode(m0, 64, 64)
    print("rgb variant keeps .a/.g identical:", bool(np.array_equal(ax, bx) and np.array_equal(ay, by)))
    c = rgb_decode(m, 64, 64) / 127.5 - 1; n = c / np.linalg.norm(c, axis=2, keepdims=True)
    ref = np.stack([nx, ny, np.sqrt(1 - nx * nx - ny * ny)], -1)
    ang = np.degrees(np.arccos(np.clip((n * ref).sum(-1), -1, 1)))
    print("rgb normal angle error: mean %.2f  p99 %.2f  max %.2f deg" % (ang.mean(), np.percentile(ang, 99), ang.max()))


# --- colour pictures (the larger textures: tools/gen_hd.py) ---------------------------------------------------

def bc1_blocks(rgb):
    """(N, 8) uint8 BC1 (DXT1, four-colour mode) blocks of an (H, W, 3) uint8 picture, H and W multiples of 4: endpoints at the ends
    of each block's principal colour axis, refitted once by least squares to the chosen indices; nearest of the four colours."""
    b = np.stack([_blockify(rgb[..., c].astype(np.float32)) for c in range(3)], -1)          # (N, 16, 3)
    mean = b.mean(1, keepdims=True); d = b - mean
    cov = np.einsum("nki,nkj->nij", d, d)
    v = (b.max(1) - b.min(1)) + 1e-3                                                         # start: the box diagonal
    for _ in range(4): v = np.einsum("nij,nj->ni", cov, v); v /= np.linalg.norm(v, axis=1, keepdims=True) + 1e-9
    t = np.einsum("nki,ni->nk", d, v)
    e0 = mean[:, 0] + v * t.max(1)[:, None]; e1 = mean[:, 0] + v * t.min(1)[:, None]

    def q565(e):
        r = np.clip(np.round(e[:, 0] * 31 / 255), 0, 31).astype(np.int32); g = np.clip(np.round(e[:, 1] * 63 / 255), 0, 63).astype(np.int32)
        bl = np.clip(np.round(e[:, 2] * 31 / 255), 0, 31).astype(np.int32)
        return (r << 11) | (g << 5) | bl, np.stack([(r << 3) | (r >> 2), (g << 2) | (g >> 4), (bl << 3) | (bl >> 2)], 1).astype(np.float32)

    def indices(c0, c1):
        pal = np.stack([c0, c1, (2 * c0 + c1) / 3, (c0 + 2 * c1) / 3], 1)                   # (N, 4, 3)
        return ((b[:, :, None, :] - pal[:, None, :, :]) ** 2).sum(3).argmin(2)
    w0, c0 = q565(e0); w1, c1 = q565(e1); idx = indices(c0, c1)
    wt = np.array([1.0, 0.0, 2 / 3, 1 / 3], np.float32)[idx]                                 # refit: b ~ wt * e0 + (1 - wt) * e1
    a = (wt * wt).sum(1); bb = (wt * (1 - wt)).sum(1); c = ((1 - wt) ** 2).sum(1); det = a * c - bb * bb; ok = det > 1e-3
    p = np.einsum("nk,nki->ni", wt, b); q = np.einsum("nk,nki->ni", 1 - wt, b); dd = np.where(ok, det, 1)[:, None]
    f0 = np.where(ok[:, None], (c[:, None] * p - bb[:, None] * q) / dd, e0); f1 = np.where(ok[:, None], (a[:, None] * q - bb[:, None] * p) / dd, e1)
    w0, c0 = q565(f0); w1, c1 = q565(f1)
    sw = w0 < w1; w0, w1 = np.where(sw, w1, w0), np.where(sw, w0, w1); c0, c1 = np.where(sw[:, None], c1, c0), np.where(sw[:, None], c0, c1)
    idx = indices(c0, c1); idx[w0 == w1] = 0                                                # equal endpoints would mean the 3-colour mode
    return _colour_block(w0.astype(np.uint16).astype(np.int32), w1.astype(np.int32), idx)


def colour_mips(rgb, alpha=None, min_size=4):
    """Mip chain (box filter) of an (H, W, 3) float 0..1 picture as BC1 bytes, or BC3 with alpha (H, W float 0..1) given."""
    out = []
    while True:
        c = bc1_blocks(np.clip(np.round(rgb * 255), 0, 255).astype(np.uint8))
        if alpha is not None: c = np.concatenate([alpha_blocks(np.clip(np.round(alpha * 255), 0, 255).astype(np.uint8)), c], 1)
        out.append(c.tobytes())
        h, w = rgb.shape[:2]
        if min(h, w) <= min_size: return out
        rgb = rgb.reshape(h // 2, 2, w // 2, 2, 3).mean((1, 3))
        if alpha is not None: alpha = alpha.reshape(h // 2, 2, w // 2, 2).mean((1, 3))
