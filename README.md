# Starview

Ultra fast image viewer, with HDR and RAW support.

A stripped-down, fast image viewer for Linux — a **hard fork** of
[QuickView](https://github.com/justnullname/QuickView). It keeps QuickView's
decode engine (tiled loading for huge images, prefetching, the separate decode
worker) and replaces the Windows shell with an SDL3 + SDL_GPU (Vulkan) Linux
front end.

![Starview showing a landscape in the dark theme](docs/screenshots/viewer-dark.png)

## Formats

| Kind | Extensions | Decoder |
| --- | --- | --- |
| Core | jpg, jpeg, jpe, jfif, png, apng, bmp, dib, gif, webp | libjpeg-turbo, Wuffs, libwebp |
| Animated | gif, apng, animated webp / avif / jxl | Wuffs, libwebp, libavif, libjxl |
| Extra | avif, avifs, jxl, tif, tiff, ico, cur, heic, heif, hif | libavif (dav1d), libjxl, MiniTIFF, libheif |
| RAW | nef, nrw, cr2, cr3, crw, arw, srf, sr2, dng, orf, rw2, raw, raf, rwl, 3fr, iiq, erf, mef, mrw, kdc, dcr, mos, x3f, pef, srw, r3d, ptx, cap, f4f, fff, gpr, braw, nkd | LibRaw |
| Misc | qoi, tga, ppm, pgm, pbm, pnm, wbmp | Wuffs |
| Video | webm (VP8, VP9, AV1), silent loop | libwebm, libvpx, dav1d |

HDR: PQ / HLG JPEG XL, AVIF (10-bit PQ), 16-bit PNG and UltraHDR JPEG gain maps
are presented on an HDR10 (ST2084) swapchain when the display is in HDR mode;
on an SDR display they are tone-mapped. The display's SDR white and peak
brightness come from KWin (`kscreen-doctor`) when available, falling back to
SDL's window properties. `--hdr` forces the HDR path.

## Using it

| Action | Input |
| --- | --- |
| Next / previous file (loops, folder sort order) | Right / Left, D / A, PageDown / PageUp, click or tap the left or right edge of the window |
| Zoom one step (about the cursor) | Mouse wheel, W / S, Up / Down, + / = / - |
| 100% (actual size) | Q |
| Fit to window | E |
| Fit to window ↔ 100% | Space |
| Pan | Drag, or middle-drag |
| Fullscreen on / off | F11, F, double-click |
| Play / pause animation | X |
| Step frames | Z / C |
| Seek (animations) | Click or drag the seek bar |
| Open a file | Ctrl+O (or click the empty window) |
| Rename (Enter or Tab confirms, Esc cancels) | R |
| Move to trash | Delete |
| Show / hide the info bar | I |
| A/B: plain JPEG base \| Ultra HDR gain map | H |
| Settings | Ctrl+, (or right-click → Settings) |
| Close | Esc |

Drag-and-drop a file onto the window also opens it. Zoom is capped at 400%;
zoom-out stops at fit-to-window unless "Allow zoom past window" is enabled.
The **?** in the Settings panel shows the shortcut list.

The **info bar** shows the file name on top and, below it, the position in the
folder, the image dimensions, the file size and the zoom. While a large file
decodes, the zoom slot shows `Loading NN%` and a progress bar appears at the
bottom. Animations get playback controls above the info bar: previous frame,
play / pause, next frame, a seek bar and the frame counter.

The window is **borderless**: the top-right corner carries a small control pill
with minimise, maximise/restore and close, and the window moves by dragging
anywhere on the top strip (or the pill's own padding); the outer edges resize.
In **fullscreen**, the info bar and the control pill are hidden — hover the
pointer over the area where the bar or the pill sits and they appear; move the
pointer away and they hide again.

**Rename** (R) opens a box near the bottom of the window with the name selected
up to the extension.

**Right-click** for Open with…, Copy path, Show in file manager, Rename, Delete,
Settings and Exit.

## Loading behaviour

- **Instant open**: the window appears immediately with a placeholder while the
  decode runs on a worker thread; the header (dimensions, orientation, HDR
  format) is parsed in a few milliseconds and the window is sized from it.
- **EXIF orientation** is applied at draw time, together with the pixels that
  are on screen — a newly opened file never re-orients the previous image.
- **Large JPEG XL** (≥ 50 MiB) shows a small progressive preview from the same
  decode (libjxl row callbacks), laid out at the final image's size, then
  cross-fades to the finished frame. Smaller files skip the preview entirely.
- **RAW** files show the camera's embedded JPEG preview immediately (upright,
  laid out at the developed image's dimensions) while LibRaw demosaics the full
  frame, with the loading bar driven by LibRaw's progress hook; the full render
  cross-fades in. RAW never uses the progressive snapshot preview.
- **HDR**: HDR-capable files on an HDR display are decoded directly in HDR on
  the first pass (no SDR pass, no re-decode).
- **Single instance** (default): launching `starview file` while it is already
  running hands the path to the existing window and brings it to the front via
  `xdg_activation_v1` (using the launcher's `XDG_ACTIVATION_TOKEN` when
  present). Enable "Allow multiple instances" in Settings, or pass
  `--new-instance`, to open a separate window instead.

## Settings

Ctrl+, or right-click → Settings opens a panel in the middle of the viewer with
two tabs, **Visual** and **Behaviour**. Changes apply and save at once; Esc or
the × closes it. **About Starview** at the bottom shows version, author, license
and the QuickView fork credit.

| Setting | What it does |
| --- | --- |
| **Visual tab** | |
| Theme | Dark or Light. |
| Show info bar | The bar with the file name and details (also I). |
| Info bar text size | 10–24 pt. |
| Info bar position | Bottom left / bottom right / top left / top right, or "Below the image" for a solid strip under the image. |
| Graphics card | `auto (integrated preferred)`, or a specific GPU (AMD / NVIDIA) found in sysfs; applies on the next launch via `VK_ICD_FILENAMES`. |
| **Behaviour tab** | |
| Resize window on browse | The window is resized to fit each image's aspect when you browse. |
| Maximize goes full screen | The maximize button goes straight to fullscreen and restore goes back to a window. |
| Allow zoom past window | Allow zooming out below fit-to-window. |
| Allow multiple instances | Off (default): one window; a second launch reuses it. On: each launch is its own window. |
| Always on top | Keep the window above other windows. |
| Prefetch neighbouring images | Decode the previous 2 / next 2 images in the folder in the background so arrow-key browsing is instant (on by default). |
| Set as default image viewer | Registers Starview for its image types in `~/.config/mimeapps.list` (the first-run welcome offers the same). |
| About Starview | Version, author, license, fork credit. |

### The settings file

Everything is stored in `~/.config/Starview/Starview.ini` (honours
`$XDG_CONFIG_HOME`). The first-run dialog records `[FirstRun]
AssociationsOffered=1` once it has been shown.

```ini
[View]
Theme=0                     ; 0 = Dark, 1 = Light
ShowInfoBar=1
InfoBarFontSize=12          ; 10..24 pt
InfoBarCorner=0             ; 0 bottom-left, 1 bottom-right, 2 top-left, 3 top-right, 4 below the image
ResizeWindowOnBrowseZoom=0  ; 1 = fit window to each image on browse
MaximizeIsFullscreen=0      ; 1 = maximize goes fullscreen
AllowZoomPastWindow=0       ; 1 = allow zooming out below fit-to-window
AllowMultipleInstances=0    ; 1 = every launch opens a new window
AlwaysOnTop=0               ; 1 = keep the window above other windows

[Graphics]
GpuPreference=auto          ; auto | amd | nvidia (vendor name)

[FirstRun]
AssociationsOffered=1       ; the default-viewer dialog was shown
```

## Building

Linux dependencies (Arch package names): `cmake`, `ninja`, `gcc`, `pkgconf`,
`shaderc` (for `glslc`), `wayland` (for `wayland-scanner`), `sdl3`, `freetype2`,
`libjpeg-turbo`, `libwebp`, `libavif`, `libheif`, `libjxl`, `libraw`, `libyuv`,
`libvpx`, `dav1d`, `highway`, `lcms2`, `zlib`, `vulkan-icd-loader`,
`libxkbcommon`.

The Wuffs single-file C library and libwebm are not packaged on Arch; fetch
them into `third_party/` before configuring:

```sh
git submodule update --init --recursive   # third_party/wuffs, third_party/vcpkg (Windows only)
sh scripts/fetch-wuffs.sh                 # single-file wuffs-v0.4.c at the pinned commit
sh scripts/fetch-libwebm.sh               # libwebm 1.0.0.32
```

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release \
      -DCMAKE_C_COMPILER=gcc -DCMAKE_CXX_COMPILER=g++ \
      -DSV_SHADER_DIR=shaders
cmake --build build
```

Builds `build/starview` (the viewer) plus the test tools `sv-shims-test`
(platform shim tests, run in `check()`), `sv-decode-test` (headless decode
harness) and `sv-ui-dump` (renders overlay UI states to PAM files).

Install: `cmake --install build --prefix /usr` — shaders go to
`/usr/share/starview/shaders` and the binary finds them from its own prefix.

### Arch package

`packaging/PKGBUILD` builds Starview from a self-contained source tarball
(`git archive` + pinned wuffs + libwebm 1.0.0.32); see
[packaging/README.md](packaging/README.md) for regenerating the tarball and the
installed layout. `makepkg -si` from a directory holding the PKGBUILD and the
tarball installs it.

## Command line

```
starview [options] [image]
  --boot-trace      timing trace on stderr (also SV_BOOT_TRACE=1)
  --hdr             force the HDR decode/presentation path
  --new-instance    ignore the single-instance socket for this launch
  --selftest        drive the UI with synthetic events, print a report
```

## Next to the full QuickView

Starview uses its own names everywhere, so it installs and runs alongside the
full QuickView (and any earlier build) without sharing anything:

| | Starview |
| --- | --- |
| Program | `starview` (`starview.desktop`, icon `starview`) |
| Settings | `~/.config/Starview/Starview.ini` |
| Data / cache | `~/.local/share/Starview/`, `~/.cache/Starview/` |
| Single-instance socket | abstract `starview-default` |
| File associations | `starview.desktop` entries in `~/.config/mimeapps.list` |

## License

GPL-3.0-or-later. See [LICENSE](LICENSE).

Starview is a hard fork of [QuickView](https://github.com/justnullname/QuickView)
by justnullname — GPL-3.0-or-later, with the Linux port (SDL3 + SDL_GPU/Vulkan
presenter, overlay UI, Wayland focus and colour intent), HDR pipeline (HDR10
ST2084 output, KWin brightness, ISO 21496-1 gain maps), RAW support with
embedded preview, progressive JPEG XL preview and Arch packaging added here.
