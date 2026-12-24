#!/usr/bin/env python3
"""Measure sequential image switching (arrow-key browsing) with the
neighbour prefetcher active.

Opens the first sample in one Starview instance, then hands each subsequent
file to the running window in filename order (what pressing Right does),
recording the in-app load time ([load-trace] 'load start' -> 'frame uploaded')
for each switch. Runs the walk `--runs` times and reports min/median.

Usage: measure_switch.py [samples_dir] [--runs N] [--out FILE.tsv]
"""
import argparse
import os
import re
import select
import signal
import statistics
import subprocess
import time

RE_LOAD_START = "[load-trace]"
KIND = {
    ".jpg": "JPEG", ".jpeg": "JPEG", ".jpe": "JPEG", ".jfif": "JPEG",
    ".png": "PNG", ".apng": "APNG", ".jxl": "JPEG XL", ".nef": "RAW (NEF)",
    ".cr2": "RAW (CR2)", ".arw": "RAW (ARW)", ".dng": "RAW (DNG)",
    ".avif": "AVIF", ".webp": "WebP", ".gif": "GIF", ".bmp": "BMP",
    ".tif": "TIFF", ".tiff": "TIFF", ".pfm": "PFM", ".webm": "WebM",
    ".heic": "HEIC", ".heif": "HEIF", ".ico": "ICO", ".pbm": "PBM",
}
RE_TIME = re.compile(r"\[load-trace\]\s+([0-9.]+) ms\s+(.*)")


def wait_frame(log, fh, timeout, since_bytes=None):
    """Wait for a '[load-trace] ... frame uploaded' line after the current EOF."""
    if since_bytes is None:
        fh.seek(0, os.SEEK_END)
    buf = b""
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        r, _, _ = select.select([fh], [], [], 0.2)
        if r:
            buf += os.read(fh.fileno(), 1 << 20)
        for line in buf.split(b"\n"):
            text = line.decode("utf-8", "replace")
            m = RE_TIME.match(text.strip())
            if m and "frame uploaded" in m.group(2):
                return float(m.group(1)), ("prefetched" in m.group(2))
    return None, False


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("samples", nargs="?", default=os.path.expanduser(
        "~/Projects/StarviewGit/TestSample"))
    ap.add_argument("--binary", default=os.path.expanduser(
        "~/Projects/StarviewGit/out/build/linux-release/starview"))
    ap.add_argument("--runs", type=int, default=2)
    ap.add_argument("--out", default="")
    args = ap.parse_args()

    env = dict(os.environ)
    env.setdefault("WAYLAND_DISPLAY", "wayland-1")
    env.setdefault("XDG_RUNTIME_DIR", "/run/user/1000")

    files = sorted(f for f in os.listdir(args.samples)
                   if os.path.isfile(os.path.join(args.samples, f)))
    samples = {f: [] for f in files[1:]}
    hit = {f: 0 for f in files[1:]}

    for run in range(args.runs):
        log = f"/tmp/sv_seq_{os.getpid()}_{run}.log"
        if os.path.exists(log):
            os.remove(log)
        lf = open(log, "wb")
        p = subprocess.Popen([args.binary, "--boot-trace",
                              os.path.join(args.samples, files[0])],
                             env=env, stderr=lf, stdout=subprocess.DEVNULL)
        try:
            fh = open(log, "rb")
            # boot frame + let the prefetcher finish the first neighbours
            wait_frame(log, fh, 60)
            time.sleep(1.5)
            for f in files[1:]:
                target = os.path.join(args.samples, f)
                subprocess.run([args.binary, target], env=env,
                               stdout=subprocess.DEVNULL,
                               stderr=subprocess.DEVNULL, timeout=30)
                ms, was_prefetch = wait_frame(log, fh, 60)
                if ms is not None:
                    samples[f].append(ms)
                    if was_prefetch:
                        hit[f] += 1
                time.sleep(0.6)
            fh.close()
        finally:
            p.send_signal(signal.SIGTERM)
            try:
                p.wait(timeout=10)
            except Exception:
                p.kill()
            lf.close()
            try:
                os.remove(log)
            except OSError:
                pass

    rows = ["file\ttype\tsize_bytes\tswitch_min_ms\tswitch_med_ms\tprefetched"]
    for f in files[1:]:
        p = os.path.join(args.samples, f)
        kind = KIND.get(os.path.splitext(f)[1].lower(), "?")
        vals = samples[f]
        if vals:
            row = (f"{f}\t{kind}\t{os.path.getsize(p)}\t{min(vals):.2f}\t"
                   f"{statistics.median(vals):.2f}\t{hit[f]}/{len(vals)}")
        else:
            row = f"{f}\t{kind}\t{os.path.getsize(p)}\tTIMEOUT\tTIMEOUT\t0/0"
        rows.append(row)
        print(row, flush=True)

    if args.out:
        os.makedirs(os.path.dirname(args.out), exist_ok=True)
        with open(args.out, "w") as fh2:
            fh2.write("\n".join(rows) + "\n")


if __name__ == "__main__":
    main()
