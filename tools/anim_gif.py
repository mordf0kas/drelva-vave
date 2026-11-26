# SPDX-License-Identifier: GPL-3.0-only
"""Frames from tools/anim.mjs as an animated GIF (and, with --sheet, a contact sheet of a few frames).
  python tools/anim_gif.py FRAMES.raw OUT.gif FPS [--scale 2] [--sheet SHEET.png]"""
import sys

import numpy as np
from PIL import Image


def frames(path):
    raw = np.fromfile(path, dtype=">u2").reshape(-1, 240, 240).astype(np.uint32)
    r = ((raw >> 11) & 31) * 255 // 31
    g = ((raw >> 5) & 63) * 255 // 63
    b = (raw & 31) * 255 // 31
    return [Image.fromarray(np.stack([r[i], g[i], b[i]], -1).astype(np.uint8)) for i in range(raw.shape[0])]


def main():
    args = sys.argv[1:]
    src, out, fps = args[0], args[1], float(args[2])
    scale = int(args[args.index("--scale") + 1]) if "--scale" in args else 2
    ims = [im.resize((240 * scale, 240 * scale), Image.NEAREST) for im in frames(src)]
    ims[0].save(out, save_all=True, append_images=ims[1:], duration=int(1000 / fps), loop=0, optimize=False)
    if "--sheet" in args:
        pick = ims[:: max(1, len(ims) // 6)][:6]
        sheet = Image.new("RGB", (len(pick) * (240 * scale + 6), 240 * scale), (40, 40, 40))
        for i, im in enumerate(pick):
            sheet.paste(im, (i * (240 * scale + 6), 0))
        sheet.save(args[args.index("--sheet") + 1])


if __name__ == "__main__":
    main()
