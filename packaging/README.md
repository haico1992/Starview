# Packaging (Arch Linux)

Starview is a hard fork of [QuickView](https://github.com/justnullname/QuickView)
by justnullname (GPL-3.0-or-later); this repo is the Linux port.

`PKGBUILD` builds Starview from a self-contained source tarball:

| File | Origin |
| --- | --- |
| `Starview/`, `CMakeLists.txt`, `tests/`, `packaging/`, `LICENSE` | `git archive HEAD` of this repo |
| `third_party/wuffs/release/c/wuffs-v0.4.c` (+ LICENSEs) | google/wuffs @ `3f03a885b4aedf236fa52e8cb94baf3fa2ef9a24` (the git submodule pin, fetched as a single file with `scripts/fetch-wuffs.sh`) |
| `third_party/libwebm/` | webmproject/libwebm tag `libwebm-1.0.0.32` (not packaged on Arch) |

The tarball is laid out as `starview-1.0.0/` so `makepkg` unpacks it into `$srcdir`.

## Regenerating the tarball

```sh
version=1.0.0
rm -rf /tmp/svrel && mkdir -p /tmp/svrel/starview-$version
git archive HEAD | tar -x -C /tmp/svrel/starview-$version
(cd /tmp/svrel/starview-$version && sh scripts/fetch-wuffs.sh \
    && git clone --depth 1 --branch libwebm-1.0.0.32 \
         https://github.com/webmproject/libwebm third_party/libwebm \
    && rm -rf third_party/libwebm/.git third_party/vcpkg)
tar -C /tmp/svrel -czf packaging/starview-$version.tar.gz starview-$version
sha256sum packaging/starview-$version.tar.gz   # paste into PKGBUILD sha256sums
```

## Build & test

```sh
cp packaging/PKGBUILD packaging/starview-1.0.0.tar.gz /tmp/aurbuild/
cd /tmp/aurbuild && makepkg -si          # add --nodeps to skip pacman dep checks
```

The build uses **gcc** (Arch's default toolchain) and `shaderc` for `glslc`;
clang also works (`-DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++`).

## Installed layout

```
/usr/bin/starview
/usr/share/starview/shaders/*.spv
/usr/share/applications/starview.desktop
/usr/share/icons/hicolor/{16..512}x{16..512}/apps/starview.png
/usr/share/licenses/starview/LICENSE
```

The binary finds the shaders from its own prefix (`/usr/bin` -> `/usr/share/starview/shaders`)
and keeps a portable fallback (`shaders/` next to the exe) for the test tarball.

## Runtime notes

- `libkscreen` (`kscreen-doctor`) is an optional dependency: the KDE helper is
  queried for HDR display brightness; without it the app reads SDL window
  properties instead.
- Build-script scripts pass `-DSV_SHADER_DIR=shaders` so no absolute build-tree
  path is compiled into the binary.
