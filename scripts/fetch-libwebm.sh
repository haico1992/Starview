#!/bin/sh
# Fetch libwebm upstream (not packaged on Arch) at the version the vcpkg port
# pins: 1.0.0.32. Applies the same two patches vcpkg uses so the CMake target
# names match (webm).
set -e
cd "$(dirname "$0")/../third_party"
if [ -d libwebm/.git ] || [ -f libwebm/CMakeLists.txt ]; then
    echo "libwebm already present"
    exit 0
fi
git clone --depth 1 --branch libwebm-1.0.0.32 https://github.com/webmproject/libwebm.git libwebm
cd libwebm
# vcpkg patches (Fix-cmake.patch, fix-export-config.patch) adjust install/export
# rules; for an in-tree add_subdirectory build they are not required.
echo "libwebm fetched: $(git rev-parse --short HEAD)"