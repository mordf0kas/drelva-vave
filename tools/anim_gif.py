# SPDX-License-Identifier: GPL-3.0-only
"""Turn frames from tools/anim_frames.mjs into a GIF.
   python tools/anim_gif.py IN.raw FPS OUT.gif [SCALE]"""
import sys

import numpy as np
from PIL import Image


def main():
    src, fps, dst = sys.argv[1], float(sys.argv[2]), sys.argv[3]
    scale = int(sys.argv[4]) if len(sys.argv) > 4 else 1
    data = np.fromfile(src, dtype=">u2").reshape(-1, 240, 240).astype(np.uint32)
    frames = []
    for d in data:
        r = ((d >> 11) & 31) * 255 // 31
        g = ((d >> 5) & 63) * 255 // 63
        b = (d & 31) * 255 // 31
        im = Image.fromarray(np.dstack([r, g, b]).astype(np.uint8))
        if scale > 1:
            im = im.resize((240 * scale, 240 * scale), Image.NEAREST)
        frames.append(im.quantize(colors=128, method=Image.Quantize.MEDIANCUT))
    frames[0].save(dst, save_all=True, append_images=frames[1:], duration=int(1000 / fps), loop=0, optimize=True)
    print(f"{len(frames)} frames -> {dst}")


if __name__ == "__main__":
    main()
