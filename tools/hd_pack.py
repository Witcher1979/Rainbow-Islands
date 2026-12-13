"""Rainbow Islands HD art pack helper (needs Python 3 with numpy and Pillow).

The game can draw replacement art for any tile, sprite or screen cell (see src/hdpack.h). This script
helps make a pack from the originals the game dumps:

  1. dump the originals while playing:        RainbowIslands.exe --hd-dump hd_dump
     (or headless: ri_headless ... --hd-dump hd_dump)
  2. make a starter pack (smooth 4x upscale):   python hd_pack.py starter hd_dump hd
  3. look at what there is:                     python hd_pack.py sheet hd_dump sheets
  4. replace pictures in hd/ with your own art, one at a time. Same file name; any size (4x = 32x32 for a
     tile). Delete a picture to go back to the original pixels for it.

The starter upscale is only a starting point: each colour area of the original is traced with smooth
outlines at 8x and reduced to 4x, so edges come out rounded and anti-aliased instead of blocky.
"""
import csv, os, shutil, sys
import numpy as np
from PIL import Image


def _blur(m, sigma):
    """Separable Gaussian blur of a float array (edges extended)."""
    r = int(sigma * 3 + 0.5)
    k = np.exp(-0.5 * (np.arange(-r, r + 1) / sigma) ** 2); k /= k.sum()
    p = np.pad(m, r, mode='edge')
    v = sum(k[i] * p[i:i + m.shape[0], :] for i in range(2 * r + 1))
    return sum(k[i] * v[:, i:i + m.shape[1]] for i in range(2 * r + 1))


def smooth_upscale(rgba, scale=4, oversample=2, context=None, border=0):
    """Smooth-outline upscale of a small RGBA picture: every colour (and 'transparent') becomes a mask that is
    upscaled and softened; each output pixel takes the colour whose mask is strongest. Done at
    scale*oversample and then averaged down, which anti-aliases the outlines. context: the same picture with
    `border` pixels of its surroundings, so neighbouring tiles join without seams."""
    if context is not None:
        src = np.asarray(context, dtype=np.uint8); pad = border
    else:
        a = np.asarray(rgba, dtype=np.uint8); pad = 2
        src = np.pad(a, ((pad, pad), (pad, pad), (0, 0)), mode='edge')
    h, w = src.shape[0] - 2 * pad, src.shape[1] - 2 * pad
    key = src[..., 0].astype(np.int64) << 24 | src[..., 1].astype(np.int64) << 16 | src[..., 2].astype(np.int64) << 8 | src[..., 3]
    key = np.where(src[..., 3] == 0, -1, key)                    # all transparent pixels are one class
    S = scale * oversample
    H, W = src.shape[0] * S, src.shape[1] * S
    best = np.full((H, W), -1e9, np.float32)
    out = np.zeros((H, W, 4), np.float32)
    for c in np.unique(key):
        m = np.asarray(Image.fromarray((key == c).astype(np.float32), 'F').resize((W, H), Image.BICUBIC))
        m = _blur(m, 0.4 * S)
        take = m > best
        best = np.where(take, m, best)
        out[take] = np.zeros(4, np.float32) if c == -1 else np.array([(c >> 24) & 255, (c >> 16) & 255, (c >> 8) & 255, c & 255], np.float32)
    pm = out.copy(); pm[..., :3] *= pm[..., 3:4] / 255.0          # premultiplied average down to scale x
    pm = pm.reshape(H // oversample, oversample, W // oversample, oversample, 4).mean(axis=(1, 3))
    al = pm[..., 3:4]
    rgb = np.where(al > 0, pm[..., :3] * 255.0 / np.maximum(al, 1e-6), 0)
    res = np.concatenate([rgb, al], axis=2)
    q = pad * scale
    res = res[q:q + h * scale, q:q + w * scale]
    return Image.fromarray(np.clip(res + 0.5, 0, 255).astype(np.uint8), 'RGBA')


def starter(dump, pack, kinds='tsoc'):
    os.makedirs(pack, exist_ok=True)
    rows = list(csv.DictReader(open(os.path.join(dump, 'index.csv'))))
    n = 0
    for r in rows:
        if r['kind'] not in kinds:
            continue
        dst = os.path.join(pack, r['file'])
        if os.path.exists(dst):                                   # never overwrite art that is already there
            continue
        im = Image.open(os.path.join(dump, r['file'])).convert('RGBA')
        ctx = os.path.join(dump, 'context', r['file'])
        if os.path.exists(ctx):                                   # background tiles: upscale with their surroundings
            smooth_upscale(im, context=Image.open(ctx).convert('RGBA'), border=4).save(dst)
        else:
            smooth_upscale(im).save(dst)
        n += 1
    if os.path.exists(os.path.join(dump, 'palettes.txt')):
        shutil.copy(os.path.join(dump, 'palettes.txt'), os.path.join(pack, 'palettes.txt'))
    print('%d pictures written to %s' % (n, pack))


def sheet(dump, outdir, per_row=32):
    """Contact sheets of the dumped originals (one per kind), with the file names in a matching .csv."""
    os.makedirs(outdir, exist_ok=True)
    rows = list(csv.DictReader(open(os.path.join(dump, 'index.csv'))))
    for kind in 'tsoc':
        rs = [r for r in rows if r['kind'] == kind]
        if not rs:
            continue
        cw = max(int(r['width']) for r in rs) + 2; ch = max(int(r['height']) for r in rs) + 2
        nr = (len(rs) + per_row - 1) // per_row
        S = Image.new('RGBA', (per_row * cw, nr * ch), (255, 0, 255, 255))
        with open(os.path.join(outdir, 'sheet_%s.csv' % kind), 'w') as f:
            f.write('file,column,row\n')
            for i, r in enumerate(rs):
                S.alpha_composite(Image.open(os.path.join(dump, r['file'])).convert('RGBA'), ((i % per_row) * cw + 1, (i // per_row) * ch + 1))
                f.write('%s,%d,%d\n' % (r['file'], i % per_row, i // per_row))
        S.resize((S.width * 3, S.height * 3), Image.NEAREST).save(os.path.join(outdir, 'sheet_%s.png' % kind))
        print('sheet_%s.png: %d pictures' % (kind, len(rs)))


if __name__ == '__main__':
    if len(sys.argv) >= 4 and sys.argv[1] == 'starter':
        starter(sys.argv[2], sys.argv[3], sys.argv[4] if len(sys.argv) > 4 else 'tsoc')
    elif len(sys.argv) >= 4 and sys.argv[1] == 'sheet':
        sheet(sys.argv[2], sys.argv[3])
    else:
        print(__doc__)
