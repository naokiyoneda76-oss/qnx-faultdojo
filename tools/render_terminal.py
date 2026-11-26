#!/usr/bin/env python3
"""render_terminal.py — render a timed serial transcript (jsonl) into a
terminal-playback mp4 with PIL + ffmpeg.

Usage:
  render_terminal.py <timed.jsonl> <out.mp4> [--speed 1.0] [--t0 0] [--t1 END]
                     [--fps 10] [--cols 110] [--rows 36] [--title TEXT]

The playback preserves the recorded line timings (scaled by --speed).
With --speed 1.0 and the full range this is a faithful, unedited
real-time rendering of the session. A title, if given, is drawn as a
small persistent header line (used for edited pieces, not for the
unedited material-A rendering).
"""
import argparse
import json
import subprocess
import sys
import textwrap

from PIL import Image, ImageDraw, ImageFont

def load_rows(path):
    rows = []
    with open(path) as f:
        for line in f:
            if line.strip():
                rows.append(json.loads(line))
    return rows

def wrap_line(line, cols):
    if line == "":
        return [""]
    return textwrap.wrap(line, cols, replace_whitespace=False,
                         drop_whitespace=False) or [""]

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("inp")
    ap.add_argument("out")
    ap.add_argument("--speed", type=float, default=1.0)
    ap.add_argument("--t0", type=float, default=0.0)
    ap.add_argument("--t1", type=float, default=None)
    ap.add_argument("--fps", type=int, default=10)
    ap.add_argument("--cols", type=int, default=110)
    ap.add_argument("--rows", type=int, default=36)
    ap.add_argument("--title", default=None)
    args = ap.parse_args()

    rows = [r for r in load_rows(args.inp) if r["t"] >= args.t0]
    if args.t1 is not None:
        rows = [r for r in rows if r["t"] <= args.t1]
    if not rows:
        print("no rows in range", file=sys.stderr)
        return 2
    end_t = rows[-1]["t"]
    start_t = rows[0]["t"]

    font = ImageFont.truetype("/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf", 16)
    bold = ImageFont.truetype("/usr/share/fonts/truetype/dejavu/DejaVuSansMono-Bold.ttf", 16)
    cw = 9.6  # DejaVu Sans Mono advance at 16px
    lh = 20
    pad = 16
    W = int(cw * args.cols) + pad * 2
    header = 30 if args.title else 0
    H = lh * args.rows + pad * 2 + header

    duration = (end_t - start_t) / args.speed + 0.6
    nframes = int(duration * args.fps) + 1

    ff = subprocess.Popen([
        "ffmpeg", "-y", "-f", "rawvideo", "-pix_fmt", "rgb24",
        "-s", f"{W}x{H}", "-r", str(args.fps), "-i", "-",
        "-an", "-c:v", "libx264", "-pix_fmt", "yuv420p", "-crf", "20",
        "-preset", "medium", args.out,
    ], stdin=subprocess.PIPE, stderr=subprocess.DEVNULL)

    # pre-wrap all lines once
    wrapped = [(r["t"], wrap_line(r["line"], args.cols)) for r in rows]

    screen = []  # list of visible text lines (wrapped)
    wi = 0
    for fi in range(nframes):
        t_now = start_t + (fi / args.fps) * args.speed
        while wi < len(wrapped) and wrapped[wi][0] <= t_now:
            screen.extend(wrapped[wi][1])
            wi += 1
        img = Image.new("RGB", (W, H), (8, 10, 14))
        d = ImageDraw.Draw(img)
        if args.title:
            d.text((pad, 6), args.title, font=bold, fill=(150, 200, 255))
            d.line([(0, header - 4), (W, header - 4)], fill=(60, 70, 90))
        y = pad + header
        for line in screen[-args.rows:]:
            col = (225, 230, 238)
            if line.startswith("=====") or line.startswith("FAULTDOJO"):
                col = (140, 210, 255)
            elif "NOT RECOVERED" in line:
                col = (255, 170, 130)
            elif "VERDICT" in line or "RECOVERED" in line:
                col = (150, 240, 170)
            elif "CHAIN" in line and "holder=" in line:
                col = (255, 230, 150)
            d.text((pad, y), line, font=font, fill=col)
            y += lh
        ff.stdin.write(img.tobytes())
    ff.stdin.close()
    ff.wait()
    print(f"wrote {args.out}: {nframes} frames, {duration:.1f}s playback")
    return 0

if __name__ == "__main__":
    sys.exit(main())
