cmake_minimum_required(VERSION 3.16)
project(px68k_windows C CXX RC)

# Toolchain: MSYS2 + MinGW-w64 only (see ../x68k_mcp.md 1.2). Configure with
#   cmake -S windows -B windows/build -G "MinGW Makefiles"
# from an MSYSTEM=MINGW64 shell.

# An unset build type means no optimization at all: the core then runs at
# about a third of real-time speed.
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

set(CMAKE_C_STANDARD 99)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_CXX_STANDARD 14)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_OBJECT_PATH_MAX 160)

if(NOT CORE_DIR)
    set(CORE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../px68k-libretro)
endif()
get_filename_component(CORE_DIR ${CORE_DIR} ABSOLUTE)

# No IMPORTED_TARGET: that form makes CMake pass pkg-config's *exact resolved
# file path* (e.g. .../libSDL2.dll.a) straight to the linker, which bypasses
# -static below entirely (a fixed path isn't subject to the linker's .a-vs-
# .dll.a search preference). Plain variables give bare "-lSDL2"/"-lz", so
# -static can actually pick the true static archive over the import lib.
find_package(PkgConfig REQUIRED)
pkg_check_modules(SDL2 REQUIRED sdl2)
pkg_check_modules(ZLIB_PC REQUIRED zlib)

# Source list mirrors px68k-libretro/Makefile.common with PX68K_DUAL_CPU
# (C68K 68000 + Musashi 68030/040 runtime dispatch).
set(CORE_C_SOURCES
    ${CORE_DIR}/m68000/c68k/c68k.c
    ${CORE_DIR}/m68000/c68k/c68kexec.c
    ${CORE_DIR}/m68000/musashi/m68kcpu.c
    ${CORE_DIR}/m68000/musashi/m68kops.c
    ${CORE_DIR}/m68000/musashi/softfloat/softfloat.c

    ${CORE_DIR}/x68k/adpcm.c
    ${CORE_DIR}/x68k/bg.c
    ${CORE_DIR}/x68k/crtc.c
    ${CORE_DIR}/x68k/dmac.c
    ${CORE_DIR}/x68k/fdc.c
    ${CORE_DIR}/x68k/fdd.c
    ${CORE_DIR}/x68k/disk_d88.c
    ${CORE_DIR}/x68k/disk_dim.c
    ${CORE_DIR}/x68k/disk_xdf.c
    ${CORE_DIR}/x68k/gvram.c
    ${CORE_DIR}/x68k/ioc.c
    ${CORE_DIR}/x68k/irqh.c
    ${CORE_DIR}/x68k/mem_wrap.c
    ${CORE_DIR}/x68k/mercury.c
    ${CORE_DIR}/x68k/mercury_mu4.c
    ${CORE_DIR}/x68k/mfp.c
    ${CORE_DIR}/x68k/palette.c
    ${CORE_DIR}/x68k/midi.c
    ${CORE_DIR}/x68k/pia.c
    ${CORE_DIR}/x68k/rtc.c
    ${CORE_DIR}/x68k/sasi.c
    ${CORE_DIR}/x68k/spc030.c
    ${CORE_DIR}/x68k/scc.c
    ${CORE_DIR}/x68k/scsi.c
    ${CORE_DIR}/x68k/sram.c
    ${CORE_DIR}/x68k/sysport.c
    ${CORE_DIR}/x68k/tvram.c

    ${CORE_DIR}/libretro/joystick.c
    ${CORE_DIR}/libretro/keyboard.c
    ${CORE_DIR}/libretro/mouse.c
    ${CORE_DIR}/libretro/prop.c
    ${CORE_DIR}/libretro/timer.c
    ${CORE_DIR}/libretro/dswin.c
    ${CORE_DIR}/libretro/windraw.c
    ${CORE_DIR}/libretro/winui.c
    ${CORE_DIR}/libretro/dosio.c
    ${CORE_DIR}/libretro/fake.c
    ${CORE_DIR}/libretro/peace.c
    ${CORE_DIR}/libretro/state.c
    ${CORE_DIR}/libretro.c

    ${CORE_DIR}/libretro-common/compat/compat_posix_string.c
    ${CORE_DIR}/libretro-common/compat/compat_strcasestr.c
    ${CORE_DIR}/libretro-common/compat/compat_strl.c
    ${CORE_DIR}/libretro-common/compat/compat_snprintf.c
    ${CORE_DIR}/libretro-common/compat/fopen_utf8.c
    ${CORE_DIR}/libretro-common/encodings/encoding_utf.c
    ${CORE_DIR}/libretro-common/file/file_path.c
    ${CORE_DIR}/libretro-common/file/file_path_io.c
    ${CORE_DIR}/libretro-common/file/retro_dirent.c
    ${CORE_DIR}/libretro-common/streams/file_stream.c
    ${CORE_DIR}/libretro-common/streams/file_stream_transforms.c
    ${CORE_DIR}/libretro-common/string/stdstring.c
    ${CORE_DIR}/libretro-common/time/rtime.c
    ${CORE_DIR}/libretro-common/vfs/vfs_implementation.c
)

option(PX68K_ENABLE_NATIVE_SPRITE "Native sprite MMIO (0xeb7000)" ON)
if(PX68K_ENABLE_NATIVE_SPRITE)
    list(APPEND CORE_C_SOURCES
        ${CORE_DIR}/x68k/native_sprite_io.c
        ${CORE_DIR}/libretro/native_sprite.c
    )
endif()

option(PX68K_ENABLE_NATIVE_3D "Native 3D (N3D) MMIO (0xeb5000)" ON)
if(PX68K_ENABLE_NATIVE_3D)
    list(APPEND CORE_C_SOURCES
        ${CORE_DIR}/x68k/native_3d_io.c
        ${CORE_DIR}/libretro/native_3d.c
    )
endif()

set(CORE_CXX_SOURCES
    ${CORE_DIR}/fmgen/fmg_wrap.cpp
    ${CORE_DIR}/fmgen/fmgen.cpp
    ${CORE_DIR}/fmgen/fmtimer.cpp
    ${CORE_DIR}/fmgen/opm.cpp
    ${CORE_DIR}/fmgen/opna.cpp
    ${CORE_DIR}/fmgen/psg.cpp
)

set(FRONTEND_SOURCES
    main.c
    arcl_control.c
    arcl_l0.c
    arcl_l1.c
    arcl_l2.c
    arcl_l3.c
    arcl_l4.c
    arcl_opm.c
    arcl_paths.c
    arcl_watchpoint.c
    base64.c
    cpu_dispatch.c
    cpu_c68k_impl.c
    cpu_musashi_impl.c
    px68k_m68030_fline.c
    frontend_cpu_win.c
    frontend_core.c
    m68k_disasm.c
    mcp_json.c
    mcp_server.c
    mutex_lock.c
    png_write.c
    wav_write.c
    app.rc # app.manifest: UTF-8 process code page
)

add_executable(arcl_windows_x68k
    ${CORE_C_SOURCES}
    ${CORE_CXX_SOURCES}
    ${FRONTEND_SOURCES}
)

target_include_directories(arcl_windows_x68k PRIVATE
    ${CORE_DIR}
    ${CORE_DIR}/libretro-common/include
    ${CORE_DIR}/libretro
    ${CORE_DIR}/x68k
    ${CORE_DIR}/fmgen
    ${CORE_DIR}/m68000
    ${CORE_DIR}/m68000/musashi
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${SDL2_INCLUDE_DIRS}
    ${ZLIB_PC_INCLUDE_DIRS}
)
target_link_directories(arcl_windows_x68k PRIVATE ${SDL2_LIBRARY_DIRS} ${ZLIB_PC_LIBRARY_DIRS})

# Dual CPU (C68K + Musashi 030/040): per-source backend defines isolate C68K
# vs Musashi inside m68000.c wrappers.
set_source_files_properties(
    ${CMAKE_CURRENT_SOURCE_DIR}/cpu_c68k_impl.c
    ${CORE_DIR}/m68000/c68k/c68k.c
    ${CORE_DIR}/m68000/c68k/c68kexec.c
    PROPERTIES COMPILE_DEFINITIONS "HAVE_C68K;C68K_NO_JUMP_TABLE;PX68K_DUAL_CPU"
)
set_source_files_properties(
    ${CMAKE_CURRENT_SOURCE_DIR}/cpu_musashi_impl.c
    ${CORE_DIR}/m68000/musashi/m68kcpu.c
    ${CORE_DIR}/m68000/musashi/m68kops.c
    ${CORE_DIR}/m68000/musashi/softfloat/softfloat.c
    PROPERTIES COMPILE_DEFINITIONS "HAVE_MUSASHI;PX68K_DUAL_CPU"
)

# ARCL_WATCHPOINT enables the minimal-diff hook points added to
# x68k/mem_wrap.c for the L2 debug layer (x68k_mcp.md 0.1.1); undefining it
# reverts mem_wrap.c to byte-identical upstream behavior.
target_compile_definitions(arcl_windows_x68k PRIVATE
    __LIBRETRO__
    PX68K_DUAL_CPU
    HAVE_NO_LANGEXTRA
    USE_LIBRETRO_VFS
    PX68K_VERSION="0.15+"
    GIT_VERSION=""
    ARCL_WATCHPOINT
    ARCL_OPM_SHADOW
)
if(PX68K_ENABLE_NATIVE_SPRITE)
    target_compile_definitions(arcl_windows_x68k PRIVATE USE_NATIVE_SPRITE_IO)
endif()
if(PX68K_ENABLE_NATIVE_3D)
    target_compile_definitions(arcl_windows_x68k PRIVATE USE_NATIVE_3D_IO)
endif()

# fmgen is old-style, loosely-typed C++; Makefile.libretro compiles it with
# -fpermissive too.
set_source_files_properties(${CORE_CXX_SOURCES} PROPERTIES COMPILE_FLAGS "-fpermissive")

# Everything statically linked (see -static below, which makes the linker
# prefer these .a archives over their .dll.a/.dll counterparts): SDL2 and
# zlib's extra transitive Win32 dependencies (imm32/ole32/oleaut32/version/
# uuid/setupapi/dinput8) come from `pkg-config --static --libs sdl2`, minus
# -lSDL2main/-mwindows (this project keeps a plain console-subsystem main()
# for --mcp's stdio JSON-RPC; SDL2main's WinMain would break that).
target_link_libraries(arcl_windows_x68k PRIVATE
    SDL2 z
    winmm imm32 ole32 oleaut32 version uuid setupapi dinput8
)

if(MINGW)
    # -static: single self-contained arcl_windows_x68k.exe (no SDL2.dll/
    # zlib1.dll/libwinpthread-1.dll alongside it - x68k_mcp.md notes this as
    # the "standalone exe" deployment option). Only Windows' own system DLLs
    # (kernel32/user32/gdi32/msvcrt/...) remain as dependencies.
    target_link_options(arcl_windows_x68k PRIVATE -static)
endif()
