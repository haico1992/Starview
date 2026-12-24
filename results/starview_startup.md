# Starview startup / switching benchmark

Measured 2026-12-24 on the dev laptop (CachyOS, KDE Plasma Wayland, AMD Radeon 780M
iGPU — the default preference, 16-core CPU). Battery/AC: AC.

Method (see `scripts/measure_startup.py`):

- **startup_ms** — fresh process per run: `starview --boot-trace <file>`,
  from program start to the frame uploaded (`[boot-trace] ... frame uploaded`).
  Includes SDL init, GPU presenter setup, window creation, decode and upload.
- **switch_ms** — app already open: a second `starview <file>` hands the path to
  the running instance; time from the first `[load-trace] load start` to
  `[load-trace] frame uploaded` (in-app, excludes IPC/window raise).
- 3 runs each, report min and median. Error bars are a few ms (median vs min
  differs mostly from cold/warm page cache).

Raw data: `results/starview_startup.tsv`

| file | type | size (bytes) | startup min/med (ms) | switch min/med (ms) |
| --- | --- | ---: | ---: | ---: |
| DSC_3556-2.jpg | JPEG | 5,892,369 | 187.21 / 187.62 | 199.32 / 207.36 |
| DSC_3556-4.jxl | JPEG XL | 2,297,247 | 175.09 / 179.66 | 164.67 / 174.86 |
| DSC_3556-8.jxl | JPEG XL | 79,208,293 | 536.10 / 543.88 | 510.30 / 553.77 |
| DSC_3556.NEF | RAW (NEF) | 25,647,174 | 728.24 / 741.36 | 717.55 / 868.86 |
| DSC_6055.png | PNG | 12,406,229 | 71.98 / 76.71 | 64.38 / 64.39 |
| DSC_6278-2.jpg | JPEG | 2,632,719 | 56.67 / 59.25 | 46.86 / 47.10 |
| DSC_6794-2.jpg | JPEG | 5,005,004 | 105.77 / 107.42 | 104.60 / 104.86 |
| DSC_7318.JPG | JPEG | 841,712 | 53.67 / 57.80 | 16.90 / 22.39 |
| [007767]-2.jpg | JPEG | 5,012,458 | 116.34 / 117.62 | 105.99 / 112.02 |
| [007767].jpg | JPEG | 4,802,424 | 111.35 / 165.06 | 151.22 / 151.82 |
| hdr_cosmos01650_cicp9-16-9_yuv420_limited_qp10.avif | AVIF (HDR) | 260,971 | 107.97 / 108.58 | 81.89 / 82.43 |

Notes:

- ~50 ms of every startup is SDL/GPU/window init (a blank launch is ~50 ms to first
  present); the rest is decode + upload.
- Switch time excludes the already-paid window/GPU init, but goes through the same
  decode path (decode worker start, header wait, upload) — hence close to startup
  for small files and larger for NEF/large JXL.
- The 79 MB JXL (DSC_3556-8) uses the progressive preview path; the number above is
  the full-frame upload, the progressive preview appears much earlier.
