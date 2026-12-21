# Packaging (Arch Linux / AUR)

Starview is a hard fork of [QuickView](https://github.com/justnullname/QuickView)
by justnullname (GPL-3.0-or-later); this repo is the Linux port.

`PKGBUILD` builds Starview from public sources, all pinned by `sha256sums`:

| Source | Origin |
| --- | --- |
| `starview-$pkgver.tar.gz` | `https://github.com/haico1992/Starview/archive/$_commit.tar.gz` — the release commit (`_commit` in the PKGBUILD) |
| `wuffs-v0.4.c` + its LICENSEs | google/wuffs @ `_wuffspin` (the `third_party/wuffs` submodule pin), fetched as single files |
| `libwebm-$_libwebmver.tar.gz` | webmproject/libwebm tag `libwebm-1.0.0.32` (not packaged on Arch) |

`build()` drops the wuffs file and the extracted libwebm into the source tree's
`third_party/` before configuring CMake, so no local tarball is needed.

## Building & testing

```sh
cp packaging/PKGBUILD /tmp/aurbuild/     # or aur/PKGBUILD
cd /tmp/aurbuild && makepkg -si          # add --nodeps to skip pacman dep checks
```

`makepkg` downloads the six sources, checks their sha256sums, builds with gcc +
Ninja and `shaderc`'s `glslc`, runs `sv-shims-test` in `check()` and installs:

```
/usr/bin/starview
/usr/share/starview/shaders/*.spv
/usr/share/applications/starview.desktop
/usr/share/icons/hicolor/{16..512}x{16..512}/apps/starview.png
/usr/share/licenses/starview/LICENSE
```

The binary finds the shaders from its own prefix (`/usr/bin` ->
`/usr/share/starview/shaders`); `-DSV_SHADER_DIR=shaders` keeps any absolute
build-tree path out of the binary. clang also works
(`-DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++`).

## AUR submission

`aur/PKGBUILD` + `aur/.SRCINFO` are ready to push to the AUR git repository:

```sh
git clone ssh://aur@aur.archlinux.org/starview.git
cp packaging/PKGBUILD packaging/.SRCINFO starview/
cd starview && git add PKGBUILD .SRCINFO && git commit -m "Initial upload" && git push
```

Before submitting, bump `_commit` to the pushed release commit (and `pkgver`)
whenever the source changes, then regenerate `.SRCINFO`:

```sh
makepkg --printsrcinfo > .SRCINFO
```

## Runtime notes

- `libkscreen` (`kscreen-doctor`) is an optional dependency: the KDE helper is
  queried for HDR display brightness; without it the app reads SDL window
  properties instead.
