# SPDX-License-Identifier: GPL-3.0-only
"""Where the kicks of a recording fall against an ideal beat grid: for a firmware run in fm1-emu fed with
MIDI clock (tools/fw_clock_test.sh). Every beat's kick is found by cross-correlation with the clearest kick,
then compared with a straight line at the master's exact beat length (spread, drift: the last 10 s
against the first) and with the best straight line ("left": the wander that matters; its ppm is the
recording's sample rate against the master, +399 for the FM-1's 44117.6 Hz).
  usage: python tools/kick_grid.py RUN.wav BPM [settle_s]   (numpy; the drelva-cc venv)"""
import sys
import wave

import numpy as np


def load(path):
    with wave.open(path) as w:
        n, ch, width, fs = w.getnframes(), w.getnchannels(), w.getsampwidth(), w.getframerate()
        raw = w.readframes(n)
    dt = {2: np.int16, 4: np.int32}[width]
    x = np.frombuffer(raw, dtype=dt).astype(np.float64).reshape(-1, ch).mean(axis=1)
    return x / np.abs(x).max(), fs


def main(path, bpm, settle=8.0):
    x, fs = load(path)
    beat = fs * 60.0 / bpm
    # low band: the kick
    k = int(fs / 400)
    low = np.convolve(x, np.ones(k) / k, mode="same")
    env = np.convolve(np.abs(low), np.ones(int(fs / 1000)), mode="same")
    start = int(settle * fs)
    # the first kick after the settle: the strongest rise in the first beat
    seg = env[start:start + int(beat)]
    first = start + int(np.argmax(np.diff(seg))) if len(seg) > 2 else start
    tlen = int(0.04 * fs)
    tpl = low[first - int(0.005 * fs):first - int(0.005 * fs) + tlen]
    tpl = tpl - tpl.mean()
    times = []
    pos = float(first)
    while pos + beat + 0.1 * fs < len(x):
        pos += beat
        lo, hi = int(pos - 0.03 * fs), int(pos + 0.03 * fs)
        win = low[lo - int(0.005 * fs):hi - int(0.005 * fs) + tlen]
        c = np.correlate(win - win.mean(), tpl, mode="valid")
        best = lo + int(np.argmax(c))
        times.append(best)
        pos = best                                     # follow the kicks (the grid is checked against the line below)
    t = np.array(times, dtype=float)
    idx = np.arange(len(t))
    dev = (t - (t[0] + idx * beat)) * 1000.0 / fs
    dev -= np.median(dev)
    secs = t / fs
    early = dev[secs < secs[0] + 10]
    late = dev[secs > secs[-1] - 10]
    print(f"{path}: {len(t)} beats from {secs[0]:.1f} s to {secs[-1]:.1f} s")
    print(f"  spread {dev.min():+.2f} .. {dev.max():+.2f} ms   sd {dev.std():.2f} ms   "
          f"drift {late.mean() - early.mean():+.2f} ms (last 10 s against the first)")
    # against the best straight line (its slope: how far the recording's sample rate is from nominal, or a
    # tempo that is steadily off): what is left is the wander
    slope, icept = np.polyfit(idx, t, 1)
    res = (t - (icept + idx * slope)) * 1000.0 / fs
    print(f"  against a fitted line: beat {slope * 1000.0 / fs:.3f} ms (master {beat * 1000.0 / fs:.3f}, "
          f"{(slope / beat - 1) * 1e6:+.0f} ppm)   left {res.min():+.2f} .. {res.max():+.2f} ms   sd {res.std():.2f} ms")
    worst = np.argsort(-np.abs(dev))[:5]
    print("  worst: " + ", ".join(f"{secs[i]:.1f} s {dev[i]:+.2f} ms" for i in sorted(worst)))


if __name__ == "__main__":
    main(sys.argv[1], float(sys.argv[2]), float(sys.argv[3]) if len(sys.argv) > 3 else 8.0)
