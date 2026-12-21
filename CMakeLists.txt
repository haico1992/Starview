cmake_minimum_required(VERSION 3.25)

# ============================================================================
# Starview — cross-platform build
# Windows: original MSVC + vcpkg path (unchanged behavior).
# Linux:   system libraries via pkg-config + Win32 compat layer (Phase 0).
# ============================================================================

if(WIN32)
    # Use the bundled vcpkg submodule unless a toolchain was given on the command line.
    if(NOT CMAKE_TOOLCHAIN_FILE AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/third_party/vcpkg/scripts/buildsystems/vcpkg.cmake")
        set(CMAKE_TOOLCHAIN_FILE "${CMAKE_CURRENT_SOURCE_DIR}/third_party/vcpkg/scripts/buildsystems/vcpkg.cmake" CACHE STRING "")
    endif()
    if(NOT VCPKG_TARGET_TRIPLET)
        set(VCPKG_TARGET_TRIPLET "x64-windows-static" CACHE STRING "")
    endif()
endif()

project(Starview VERSION 1.0.0 LANGUAGES C CXX)
if(WIN32)
    enable_language(RC)
endif()

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# ---------------------------------------------------------------------------
# Portable decode core (Phase 0): everything except UI/rendering/shell.
# ---------------------------------------------------------------------------
set(SV_CORE_SOURCES
    Starview/AppContext.cpp
    Starview/AppStrings.cpp
    Starview/AsyncJob.cpp
    Starview/AvifAnimator.cpp
    Starview/BootPreloader.cpp
    Starview/ColorMath.cpp
    Starview/exif.cpp
    Starview/HeavyLanePool.cpp
    Starview/IcoDecoder.cpp
    Starview/ImageEngine.cpp
    Starview/ImageLoader.cpp
    Starview/ImageLoaderSimd.cpp
    Starview/JxlAnimator.cpp
    Starview/MiniTiff.cpp
    Starview/MiniTiffCmyk.cpp
    Starview/MiniTiffLzw.cpp
    Starview/StringUtils.cpp
    Starview/TileManager.cpp
    Starview/TileMemoryManager.cpp
    Starview/TileScheduler.cpp
    Starview/WebPAnimator.cpp
    Starview/WebmAnimator.cpp
    Starview/WuffsImpl.cpp
    Starview/PreviewExtractor.cpp
    Starview/pch.cpp
)

if(WIN32)
    list(APPEND SV_CORE_SOURCES
        Starview/Mp4Animator.cpp
        Starview/DisplayColorInfo.cpp
        Starview/FileNavigator.cpp
        Starview/FileAssociationManager.cpp
    )
else()
    list(APPEND SV_CORE_SOURCES
        Starview/platform/sv_compat.cpp
        Starview/platform/sv_wic_stubs.cpp
        Starview/platform/sv_platform_linux.cpp
        Starview/platform/sv_ini.cpp
        Starview/platform/sv_single_instance.cpp
        Starview/platform/sv_file_ops.cpp
        Starview/platform/sv_mime.cpp
    )
endif()

add_library(starview-core STATIC ${SV_CORE_SOURCES})
target_include_directories(starview-core PUBLIC
    Starview
    Starview/platform   # <DirectXPackedVector.h>, <wrl/client.h> shims
)
target_precompile_headers(starview-core PRIVATE Starview/pch.h)
set_source_files_properties(Starview/WuffsImpl.cpp Starview/ImageLoaderSimd.cpp
    PROPERTIES SKIP_PRECOMPILE_HEADERS ON)

if(WIN32)
    # Static CRT for a single portable binary
    cmake_policy(SET CMP0091 NEW)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    target_compile_definitions(starview-core PRIVATE UNICODE _UNICODE)
    if(MSVC)
        target_compile_options(starview-core PRIVATE /W4 /utf-8 /permissive- /Zc:__cplusplus /bigobj /MP)
        target_compile_options(starview-core PRIVATE $<$<CONFIG:Release>:/O2 /Gw /Gy /GL>)
    endif()

    find_package(libjpeg-turbo CONFIG REQUIRED)
    find_package(hwy CONFIG REQUIRED)
    find_package(WebP CONFIG REQUIRED)
    find_package(ZLIB REQUIRED)
    find_package(libavif CONFIG REQUIRED)
    find_package(unofficial-libvpx CONFIG REQUIRED)
    find_package(unofficial-libwebm CONFIG REQUIRED)
    find_package(libyuv CONFIG REQUIRED)

    # libjxl and its static dependencies: the vcpkg port has no CMake config, so
    # the static libraries are imported by hand.
    set(_SV_VCPKG_LIBDIR "${CMAKE_CURRENT_SOURCE_DIR}/vcpkg_installed/${VCPKG_TARGET_TRIPLET}")
    function(sv_import_static target name)
        find_library(${target}_REL NAMES ${name} PATHS "${_SV_VCPKG_LIBDIR}/lib" NO_DEFAULT_PATH REQUIRED)
        find_library(${target}_DBG NAMES ${name} ${name}d PATHS "${_SV_VCPKG_LIBDIR}/debug/lib" NO_DEFAULT_PATH)
        if(NOT ${target}_DBG)
            set(${target}_DBG "${${target}_REL}")
        endif()
        add_library(${target} STATIC IMPORTED)
        set_target_properties(${target} PROPERTIES
            IMPORTED_LOCATION_RELEASE "${${target}_REL}"
            IMPORTED_LOCATION_DEBUG "${${target}_DBG}"
            MAP_IMPORTED_CONFIG_RELWITHDEBINFO Release
            MAP_IMPORTED_CONFIG_MINSIZEREL Release)
    endfunction()
    sv_import_static(sv_jxl jxl)
    sv_import_static(sv_jxl_threads jxl_threads)
    sv_import_static(sv_jxl_cms jxl_cms)
    sv_import_static(sv_brotlicommon brotlicommon)
    sv_import_static(sv_brotlidec brotlidec)
    set_target_properties(sv_jxl PROPERTIES
        INTERFACE_INCLUDE_DIRECTORIES "${_SV_VCPKG_LIBDIR}/include"
        INTERFACE_COMPILE_DEFINITIONS "JXL_STATIC_DEFINE;JXL_THREADS_STATIC_DEFINE;JXL_CMS_STATIC_DEFINE")

    target_link_libraries(starview-core PUBLIC
        avif
        unofficial::libvpx::libvpx
        unofficial::libwebm::libwebm
        yuv
        sv_jxl sv_jxl_threads sv_jxl_cms sv_brotlidec sv_brotlicommon
        libjpeg-turbo::turbojpeg-static
        hwy::hwy
        WebP::webpdemux
        WebP::webpdecoder
        ZLIB::ZLIB
        d2d1.lib d3d11.lib dxgi.lib dcomp.lib dwrite.lib windowscodecs.lib
        shcore.lib shlwapi.lib shell32.lib comctl32.lib dwmapi.lib
        mfplat.lib mfreadwrite.lib mfuuid.lib propsys.lib
    )

    # Full Windows application (original target)
    set(STARVIEW_SOURCES
        Starview/main.cpp
        Starview/ContextMenu.cpp
        Starview/CompositionEngine.cpp
        Starview/GeekContextMenu.cpp
        Starview/GeekGlass.cpp
        Starview/GeekIconData.cpp
        Starview/GeekIconLibrary.cpp
        Starview/GeekIconRenderer.cpp
        Starview/RenderEngine.cpp
        Starview/ThemePalette.cpp
        Starview/UIRenderer.cpp
        Starview/Starview.rc
    )
    add_executable(Starview WIN32 ${STARVIEW_SOURCES})
    set_target_properties(Starview PROPERTIES OUTPUT_NAME Starview)
    target_include_directories(Starview PRIVATE Starview)
    target_compile_definitions(Starview PRIVATE UNICODE _UNICODE)
    target_precompile_headers(Starview PRIVATE $<$<COMPILE_LANGUAGE:CXX>:pch.h>)
    if(MSVC)
        target_compile_options(Starview PRIVATE /W4 /utf-8 /permissive- /Zc:__cplusplus /bigobj /MP)
        target_compile_options(Starview PRIVATE $<$<CONFIG:Release>:/O2 /Gw /Gy /GL>)
        target_link_options(Starview PRIVATE /MANIFEST:NO /STACK:4194304
            $<$<CONFIG:Release>:/LTCG /OPT:REF /OPT:ICF>)
    endif()
    target_link_libraries(Starview PRIVATE starview-core)

else()
    # -----------------------------------------------------------------------
    # Linux: system dependencies via pkg-config
    # -----------------------------------------------------------------------
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(SDL3 REQUIRED IMPORTED_TARGET sdl3)
    pkg_check_modules(FREETYPE REQUIRED IMPORTED_TARGET freetype2)
    pkg_check_modules(JPEG REQUIRED IMPORTED_TARGET libjpeg)
    pkg_check_modules(TURBOJPEG REQUIRED IMPORTED_TARGET libturbojpeg)
    pkg_check_modules(HWY REQUIRED IMPORTED_TARGET libhwy)
    pkg_check_modules(WEBP REQUIRED IMPORTED_TARGET libwebp libwebpdemux)
    pkg_check_modules(AVIF REQUIRED IMPORTED_TARGET libavif)
    pkg_check_modules(HEIF REQUIRED IMPORTED_TARGET libheif)
    pkg_check_modules(JXL REQUIRED IMPORTED_TARGET libjxl libjxl_threads)
    pkg_check_modules(LIBRAW REQUIRED IMPORTED_TARGET libraw)
    # libraw.pc carries `-fopenmp`; clang maps that to -lomp (LLVM's runtime,
    # not installed on Arch). libraw.so already links libgomp dynamically, so
    # drop the link option from the imported target.
    set_target_properties(PkgConfig::LIBRAW PROPERTIES INTERFACE_LINK_OPTIONS "")
    pkg_check_modules(VPX REQUIRED IMPORTED_TARGET vpx)
    pkg_check_modules(DAV1D REQUIRED IMPORTED_TARGET dav1d)
    find_package(ZLIB REQUIRED)

    # libyuv: no pkg-config on Arch; link directly.
    find_library(YUV_LIBRARY NAMES yuv REQUIRED)
    find_path(YUV_INCLUDE_DIR NAMES libyuv.h REQUIRED)

    # libwebm: not packaged on Arch; build from upstream fetched into
    # third_party/libwebm by scripts/fetch-libwebm.sh.
    set(LIBWEBM_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/libwebm")
    if(NOT EXISTS "${LIBWEBM_DIR}/CMakeLists.txt")
        message(FATAL_ERROR "libwebm missing: run scripts/fetch-libwebm.sh first")
    endif()
    # WebmAnimator includes <webm/mkvparser/mkvparser.h> (the upstream include
    # layout). vsrc also ships a tiny include shim, but it is gitignored and so
    # missing from source tarballs: create it here.
    file(MAKE_DIRECTORY "${LIBWEBM_DIR}/webm")
    foreach(_d common mkvparser mkvmuxer)
        if(NOT EXISTS "${LIBWEBM_DIR}/webm/${_d}")
            file(CREATE_LINK "../${_d}" "${LIBWEBM_DIR}/webm/${_d}" SYMBOLIC)
        endif()
    endforeach()
    set(ENABLE_SAMPLE_PROGRAMS OFF CACHE BOOL "" FORCE)
    set(ENABLE_TESTS OFF CACHE BOOL "" FORCE)
    set(ENABLE_WEBMTS OFF CACHE BOOL "" FORCE)
    set(ENABLE_WEBMINFO OFF CACHE BOOL "" FORCE)
    add_subdirectory(${LIBWEBM_DIR} third_party/libwebm-build EXCLUDE_FROM_ALL)

    target_include_directories(starview-core PRIVATE ${YUV_INCLUDE_DIR})
    target_compile_definitions(starview-core PRIVATE SV_HAVE_LIBHEIF=1 SV_HAVE_LIBRAW=1)
    # libwebm headers: WebmAnimator includes <webm/mkvparser/mkvparser.h>
    target_include_directories(starview-core PRIVATE ${LIBWEBM_DIR})
    target_link_libraries(starview-core PUBLIC
        PkgConfig::JPEG
        PkgConfig::TURBOJPEG
        PkgConfig::HWY
        PkgConfig::WEBP
        PkgConfig::AVIF
        PkgConfig::HEIF
        PkgConfig::JXL
        PkgConfig::LIBRAW
        PkgConfig::VPX
        PkgConfig::DAV1D
        ZLIB::ZLIB
        ${YUV_LIBRARY}
        webm
        pthread
    )
    # No hardcoded -O2: Arch package builds pass CXXFLAGS (makepkg). A plain
    # local cmake Release build already defaults to -O3 (CMake Release).
    target_compile_options(starview-core PRIVATE
        -Wall -Wno-unused-variable -Wno-unused-function
        -Wno-missing-field-initializers
    )

    # -----------------------------------------------------------------------
    # Phase 0 headless decode harness (Milestone A/B)
    # -----------------------------------------------------------------------
    add_executable(sv-decode-test tests/decode_harness.cpp)
    target_link_libraries(sv-decode-test PRIVATE starview-core)
    target_compile_options(sv-decode-test PRIVATE -Wall)

    # Phase 1 headless platform-shim tests (settings / IPC / trash / sort)
    add_executable(sv-shims-test tests/platform_shims_test.cpp)
    target_link_libraries(sv-shims-test PRIVATE starview-core)
    target_compile_options(sv-shims-test PRIVATE -Wall)

    # -----------------------------------------------------------------------
    # Phase 2/4: SDL3 window + instant-open boot + SDL_GPU HDR presentation
    # -----------------------------------------------------------------------
    find_program(SV_GLSLC glslc REQUIRED)
    set(SV_SHADER_OUT_DIR ${CMAKE_CURRENT_BINARY_DIR}/shaders)
    file(MAKE_DIRECTORY ${SV_SHADER_OUT_DIR})
    set(SV_SHADER_OUTPUTS)
    foreach(shader quad.vert blit_sdr.frag hdr_linear.frag hdr_pq.frag hdr_gainmap.frag ui.frag)
        add_custom_command(
            OUTPUT ${SV_SHADER_OUT_DIR}/${shader}.spv
            COMMAND ${SV_GLSLC} -O ${CMAKE_CURRENT_SOURCE_DIR}/Starview/linux/shaders/${shader}
                    -o ${SV_SHADER_OUT_DIR}/${shader}.spv
            DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/Starview/linux/shaders/${shader}
            COMMENT "Compiling shader ${shader}"
            VERBATIM)
        list(APPEND SV_SHADER_OUTPUTS ${SV_SHADER_OUT_DIR}/${shader}.spv)
    endforeach()
    add_custom_target(sv-shaders DEPENDS ${SV_SHADER_OUTPUTS})

    # Phase 3: headless overlay snapshot tool (UI states -> PAM images)
    add_executable(sv-ui-dump
        tests/ui_dump.cpp
        Starview/linux/ui_canvas.cpp
        Starview/linux/ui_overlay.cpp)
    target_include_directories(sv-ui-dump PRIVATE Starview/linux)
    target_link_libraries(sv-ui-dump PRIVATE PkgConfig::FREETYPE)
    target_compile_options(sv-ui-dump PRIVATE -Wall)

    # xdg_activation_v1 client protocol (focus the running window; tev does the
    # same through glfwFocusWindow + its bundled GLFW's Wayland backend).
    find_program(SV_WAYLAND_SCANNER wayland-scanner REQUIRED)
    set(SV_PROTO_OUT_DIR ${CMAKE_CURRENT_BINARY_DIR}/proto)
    file(MAKE_DIRECTORY ${SV_PROTO_OUT_DIR})
    set(SV_XDG_ACTIVATION_XML ${CMAKE_CURRENT_SOURCE_DIR}/third_party/xdg-activation/xdg-activation-v1.xml)
    add_custom_command(
        OUTPUT ${SV_PROTO_OUT_DIR}/xdg-activation-v1-client-protocol.h
               ${SV_PROTO_OUT_DIR}/xdg-activation-v1-protocol.c
        COMMAND ${SV_WAYLAND_SCANNER} client-header ${SV_XDG_ACTIVATION_XML}
                ${SV_PROTO_OUT_DIR}/xdg-activation-v1-client-protocol.h
        COMMAND ${SV_WAYLAND_SCANNER} private-code ${SV_XDG_ACTIVATION_XML}
                ${SV_PROTO_OUT_DIR}/xdg-activation-v1-protocol.c
        DEPENDS ${SV_XDG_ACTIVATION_XML}
        COMMENT "Generating xdg-activation-v1 client protocol"
        VERBATIM)

    pkg_check_modules(WAYLAND_CLIENT REQUIRED IMPORTED_TARGET wayland-client)
    add_executable(starview
        Starview/linux/main_linux.cpp
        Starview/linux/gpu_presenter.cpp
        Starview/linux/gpu_select.cpp
        Starview/linux/ui_canvas.cpp
        Starview/linux/ui_overlay.cpp
        Starview/linux/wl_color_intent.cpp
        Starview/linux/wl_activation.cpp
        ${SV_PROTO_OUT_DIR}/xdg-activation-v1-protocol.c)
    target_include_directories(starview PRIVATE ${SV_PROTO_OUT_DIR})
    add_dependencies(starview sv-shaders)
    target_link_libraries(starview PRIVATE starview-core PkgConfig::SDL3 PkgConfig::FREETYPE PkgConfig::JXL PkgConfig::WAYLAND_CLIENT ${CMAKE_DL_LIBS})
    # Compiled-in fallback for running straight out of the build tree. Packagers
    # override it (-DSV_SHADER_DIR=shaders) so no absolute build path is baked
    # into the binary; the installed lookup uses the exe prefix (/usr/bin ->
    # /usr/share/starview/shaders).
    set(SV_SHADER_DIR "${SV_SHADER_OUT_DIR}" CACHE STRING
        "development shader fallback directory compiled into the binary")
    target_compile_definitions(starview PRIVATE SV_SHADER_DIR="${SV_SHADER_DIR}"
                               SV_VERSION="${PROJECT_VERSION}")
    target_compile_options(starview PRIVATE -Wall)
    # Export our wl_proxy_marshal_flags interposer (wl_color_intent.cpp) so it
    # wins the dynamic symbol lookup over libwayland-client's.
    target_link_options(starview PRIVATE -Wl,--export-dynamic)

    # -----------------------------------------------------------------------
    # Phase 6: install rules (binary + shaders next to it, .desktop, icons)
    # -----------------------------------------------------------------------
    include(GNUInstallDirs)
    install(TARGETS starview RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
    # Shaders are architecture-independent data: /usr/share/starview/shaders
    # (Arch policy: no data under /usr/bin). gpu_presenter.cpp resolves this
    # from the executable's prefix.
    install(DIRECTORY ${SV_SHADER_OUT_DIR}/
            DESTINATION ${CMAKE_INSTALL_DATADIR}/starview/shaders
            FILES_MATCHING PATTERN "*.spv")
    install(FILES ${CMAKE_CURRENT_SOURCE_DIR}/packaging/starview.desktop
            DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
    foreach(size 16 24 32 48 64 128 256 512)
        install(FILES ${CMAKE_CURRENT_SOURCE_DIR}/packaging/icons/starview-${size}.png
                DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/${size}x${size}/apps
                RENAME starview.png)
    endforeach()
    install(FILES ${CMAKE_CURRENT_SOURCE_DIR}/LICENSE
            DESTINATION ${CMAKE_INSTALL_DATADIR}/licenses/starview)
endif()