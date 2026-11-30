# ============================================================================
#  Generisk cross-toolchain til Debian/Ubuntu-baserede maskiner og CI
#  (f.eks. GitHub Actions) — IKKE Sailfish SDK.
#
#  Forudsætninger (amd64):
#    sudo apt-get install gcc-aarch64-linux-gnu g++-aarch64-linux-gnu
#
#  Nordr har ingen eksterne biblioteksafhængigheder (libdbus dlopen'es ved
#  køretid), så cross-gcc's eget sysroot er nok til at bygge.
#  CROSS_SYSROOT bruges kun af CI til qemu-selftesten (-L sysroot).
#
#  Brug:
#    RPM_BUILD_CMAKE_ARGS="-DCMAKE_TOOLCHAIN_FILE=$PWD/cmake/aarch64-cross.toolchain.cmake" \
#      ./tools/build_rpm.sh
# ============================================================================
set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SYSTEM_PROCESSOR aarch64)

set(CMAKE_C_COMPILER aarch64-linux-gnu-gcc)
set(CMAKE_CXX_COMPILER aarch64-linux-gnu-g++)

if(NOT DEFINED CROSS_SYSROOT)
  set(CROSS_SYSROOT "$ENV{CROSS_SYSROOT}")
endif()
if(NOT CROSS_SYSROOT)
  set(CROSS_SYSROOT "/opt/arm64-sysroot")
endif()

set(CMAKE_FIND_ROOT_PATH /usr/aarch64-linux-gnu ${CROSS_SYSROOT}/usr /usr)
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)

set(ENV{PKG_CONFIG_SYSROOT_DIR} "${CROSS_SYSROOT}")
set(ENV{PKG_CONFIG_LIBDIR} "${CROSS_SYSROOT}/usr/lib/aarch64-linux-gnu/pkgconfig:${CROSS_SYSROOT}/usr/share/pkgconfig:/usr/lib/aarch64-linux-gnu/pkgconfig:/usr/share/pkgconfig")

# Debian/Ubuntu placerer arkitekturspecifikke SDL2-headers i
# <sysroot>/usr/include/aarch64-linux-gnu/SDL2 — uden for cross-gcc's egne
# søgestier, så tilføj den eksplicit.
set(CMAKE_CXX_FLAGS "-I${CROSS_SYSROOT}/usr/include/aarch64-linux-gnu")

# libSDL2.so/libSDL2_ttf.so har DT_NEEDED på X11/Wayland/freetype m.fl., som
# først findes på mål-enheden (Jolla) — tillad ubesatte symboler ved link.
set(CMAKE_EXE_LINKER_FLAGS "-Wl,--allow-shlib-undefined")
set(CMAKE_SHARED_LINKER_FLAGS "-Wl,--allow-shlib-undefined")
