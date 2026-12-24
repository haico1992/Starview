#!/usr/bin/env python3
"""Measure Starview startup (cold process) and image-switch (warm handoff)
timings for every sample in a folder.

Two numbers per file:
  startup_ms — fresh process: from program start to the full frame uploaded
               ([boot-trace] "frame uploaded", includes SDL/GPU/window init)
  switch_ms  — app already open: from handing the path to the running
               instance to the new frame uploaded ([load-trace])

Usage: measure_startup.py [samples_dir] [--runs N] [--out FILE.tsv]
"""
import argparse
import os
import re
import select
import selectors
import signal
import statistics
import subprocess
import sys
import time

RE_BOOT = re.compile(r"\[boot-trace\]\s+([0-9.]+) ms\s+(.*)")
RE_LOAD = re.compile(r"\[load-trace\]\s+([0-9.]+) ms\s+(.*)")
KIND = {
    ".jpg": "JPEG", ".jpeg": "JPEG", ".jpe": "JPEG", ".jfif": "JPEG",
    ".png": "PNG", ".apng": "APNG", ".jxl": "JPEG XL", ".nef": "RAW (NEF)",
    ".cr2": "RAW (CR2)", ".arw": "RAW (ARW)", ".dng": "RAW (DNG)",
    ".avif": "AVIF", ".webp": "WebP", ".gif": "GIF", ".bmp": "BMP",
    ".tif": "TIFF", ".tiff": "TIFF", ".pfm": "PFM", ".webm": "WebM",
    ".heic": "HEIC", ".heif": "HEIF", ".ico": "ICO", ".pbm": "PBM",
}


def spawn(binary, path, env, stderr):
    return subprocess.Popen([binary, "--boot-trace", path], env=env,
                            stderr=stderr, stdout=subprocess.DEVNULL)


def wait_line(proc, pred, timeout):
    """Read stderr until pred(text) returns a non-None value."""
    sel = selectors.DefaultSelector()
    sel.register(proc.stderr, selectors.EVENT_READ)
    buf = b""
    deadline = time.monotonic() + timeout
    try:
        while time.monotonic() < deadline:
            for _ in sel.select(0.5):
                chunk = os.read(proc.stderr.fileno(), 65536)
                if not chunk:
                    return None
                buf += chunk
                while b"\n" in buf:
                    line, buf = buf.split(b"\n", 1)
                    v = pred(line.decode("utf-8", "replace"))
                    if v is not None:
                        return v
        return None
    finally:
        sel.close()


def cold_start(binary, path, env, timeout=120.0):
    proc = spawn(binary, path, env, subprocess.PIPE)
    try:
        def pred(text):
            m = RE_BOOT.match(text.strip())
            if m and "frame uploaded" in m.group(2):
                return float(m.group(1))
            return None
        return wait_line(proc, pred, timeout)
    finally:
        proc.send_signal(signal.SIGTERM)
        try:
            proc.wait(timeout=10)
        except Exception:
            proc.kill()


def wait_log_frame(log_path, timeout=60.0):
    """Wait for a fresh log file to contain a 'frame uploaded' line."""
    t0 = time.monotonic()
    while time.monotonic() - t0 < timeout:
        try:
            if b"frame uploaded" in open(log_path, "rb").read():
                return True
        except OSError:
            pass
        time.sleep(0.05)
    return False


def warm_switch(log_path, binary, target, env, timeout=90.0):
    """Hand `target` to the running instance; return its in-app load time
    (from [load-trace]) and the caller-side wall time in ms."""
    with open(log_path, "rb") as fh:
        fh.seek(0, os.SEEK_END)
        before = time.monotonic()
        subprocess.run([binary, target], env=env, stdout=subprocess.DEVNULL,
                       stderr=subprocess.DEVNULL, timeout=30)
        buf = b""
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            r, _, _ = select.select([fh], [], [], 0.25)
            if r:
                chunk = os.read(fh.fileno(), 1 << 20)
                buf += chunk
            while b"\n" in buf:
                line, buf = buf.split(b"\n", 1)
                m = RE_LOAD.match(line.decode("utf-8", "replace").strip())
                if m and "frame uploaded" in m.group(2):
                    return float(m.group(1)), (time.monotonic() - before) * 1000.0
        return None, None


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("samples", nargs="?", default=os.path.expanduser(
        "~/Projects/StarviewGit/TestSample"))
    ap.add_argument("--binary", default=os.path.expanduser(
        "~/Projects/StarviewGit/out/build/linux-release/starview"))
    ap.add_argument("--runs", type=int, default=3)
    ap.add_argument("--out", default="")
    args = ap.parse_args()

    env = dict(os.environ)
    env.setdefault("WAYLAND_DISPLAY", "wayland-1")
    env.setdefault("XDG_RUNTIME_DIR", "/run/user/1000")

    files = sorted(f for f in os.listdir(args.samples)
                   if os.path.isfile(os.path.join(args.samples, f)))

    lines = ["file\ttype\tsize_bytes\tstartup_min_ms\tstartup_med_ms\t"
             "switch_min_ms\tswitch_med_ms"]

    anchor = os.path.join(args.samples, files[0])
    for f in files:
        p = os.path.join(args.samples, f)
        ext = os.path.splitext(f)[1].lower()
        kind = KIND.get(ext, ext.lstrip(".").upper() or "?")
        size = os.path.getsize(p)

        boots = []
        for _ in range(args.runs):
            ms = cold_start(args.binary, p, env)
            if ms is not None:
                boots.append(ms)
            time.sleep(0.2)

        switches = []
        log = f"/tmp/sv_switch_{os.getpid()}.log"
        try:
            os.remove(log)
        except OSError:
            pass
        with open(log, "wb") as lf:
            primary = spawn(args.binary, anchor, env, lf)
            try:
                wait_log_frame(log)
                for _ in range(args.runs):
                    ms, _wall = warm_switch(log, args.binary, p, env)
                    if ms is not None:
                        switches.append(ms)
                    time.sleep(0.4)  # let the new image settle
            finally:
                primary.send_signal(signal.SIGTERM)
                try:
                    primary.wait(timeout=10)
                except Exception:
                    primary.kill()
        try:
            os.remove(log)
        except OSError:
            pass

        def f2(vals, fn):
            return f"{fn(vals):.2f}" if vals else "TIMEOUT"

        row = (f"{f}\t{kind}\t{size}\t"
               f"{f2(boots, min)}\t{f2(boots, statistics.median)}\t"
               f"{f2(switches, min)}\t{f2(switches, statistics.median)}")
        lines.append(row)
        print(row, flush=True)

    if args.out:
        os.makedirs(os.path.dirname(args.out), exist_ok=True)
        with open(args.out, "w") as fh:
            fh.write("\n".join(lines) + "\n")
        print(f"\nwrote {args.out}", file=sys.stderr)


if __name__ == "__main__":
    main()
