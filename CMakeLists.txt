# ============================================================================
#  Nordr — kompasdiagnostik til Jolla Phone 2026 (Sailfish OS, aarch64).
#  Én selvstændig C++17-binær uden eksterne afhængigheder (libdbus dlopen'es
#  ved køretid). Cross til aarch64: se cmake/aarch64-cross.toolchain.cmake og
#  tools/build_rpm.sh.
# ============================================================================
cmake_minimum_required(VERSION 3.16)
project(nordr LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

set(NORDR_CORE_SOURCES
  src/source.cpp
  src/guard.cpp
  src/diag.cpp
  src/sensord.cpp
  src/iio.cpp
  src/evdev.cpp
  src/scan.cpp
  src/live.cpp
)

add_executable(nordr-kompas-diag src/main.cpp ${NORDR_CORE_SOURCES})

if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
  target_compile_options(nordr-kompas-diag PRIVATE -Wall -Wextra -Wpedantic)
endif()
target_link_libraries(nordr-kompas-diag PRIVATE ${CMAKE_DL_LIBS})

install(TARGETS nordr-kompas-diag RUNTIME DESTINATION bin)

# GUI-variant til app-ikonet (lipstick understøtter ikke Terminal=true).
# SDL2 findes via pkg-config når muligt, ellers direkte i sysrootet
# (cross-build i CI: CROSS_SYSROOT, default /opt/arm64-sysroot — samme
# arm64-debs som Fastgrundr). SDL2_ttf linkes direkte (dens .pc trækker
# freetype2.pc med, som ikke ligger i sysrootet). Lokalt uden SDL2 springes
# GUI'en over; CLI bygges altid.
if(NOT DEFINED CROSS_SYSROOT)
  set(CROSS_SYSROOT "$ENV{CROSS_SYSROOT}")
endif()
if(NOT CROSS_SYSROOT)
  set(CROSS_SYSROOT "/opt/arm64-sysroot")
endif()
set(NORDR_SDL_HINTS
  "${CROSS_SYSROOT}/usr/include/SDL2"
  "${CROSS_SYSROOT}/usr/include/aarch64-linux-gnu/SDL2"
  "${CROSS_SYSROOT}/usr/lib/aarch64-linux-gnu")

find_package(PkgConfig QUIET)
if(PKG_CONFIG_FOUND)
  pkg_check_modules(SDL2PC QUIET sdl2)
endif()
find_path(SDL2_INCLUDE_DIR NAMES SDL.h PATHS ${NORDR_SDL_HINTS})
find_library(SDL2_LIBRARY NAMES SDL2 PATHS ${NORDR_SDL_HINTS})
find_path(SDL2TTF_INCLUDE_DIR NAMES SDL_ttf.h PATHS ${NORDR_SDL_HINTS})
find_library(SDL2TTF_LIBRARY NAMES SDL2_ttf PATHS ${NORDR_SDL_HINTS})
if(NOT SDL2_INCLUDE_DIR)
  find_path(SDL2_INCLUDE_DIR NAMES SDL.h)
endif()
if(NOT SDL2_LIBRARY)
  find_library(SDL2_LIBRARY NAMES SDL2)
endif()
if(NOT SDL2TTF_INCLUDE_DIR)
  find_path(SDL2TTF_INCLUDE_DIR NAMES SDL_ttf.h)
endif()
if(NOT SDL2TTF_LIBRARY)
  find_library(SDL2TTF_LIBRARY NAMES SDL2_ttf)
endif()

if(SDL2PC_FOUND)
  set(NORDR_SDL2_INC ${SDL2PC_INCLUDE_DIRS})
  set(NORDR_SDL2_LIBS ${SDL2PC_LIBRARIES})
  set(NORDR_SDL2_LIBDIRS ${SDL2PC_LIBRARY_DIRS})
elseif(SDL2_INCLUDE_DIR AND SDL2_LIBRARY)
  set(NORDR_SDL2_INC ${SDL2_INCLUDE_DIR})
  set(NORDR_SDL2_LIBS ${SDL2_LIBRARY})
  set(NORDR_SDL2_LIBDIRS "")
endif()

if(NORDR_SDL2_INC AND NORDR_SDL2_LIBS AND SDL2TTF_INCLUDE_DIR AND SDL2TTF_LIBRARY)
  add_executable(nordr-kompas-diag-gui src/gui_main.cpp ${NORDR_CORE_SOURCES})
  target_include_directories(nordr-kompas-diag-gui PRIVATE src ${NORDR_SDL2_INC} ${SDL2TTF_INCLUDE_DIR})
  if(NORDR_SDL2_LIBDIRS)
    target_link_directories(nordr-kompas-diag-gui PRIVATE ${NORDR_SDL2_LIBDIRS})
  endif()
  target_link_libraries(nordr-kompas-diag-gui PRIVATE ${NORDR_SDL2_LIBS} ${SDL2TTF_LIBRARY} ${CMAKE_DL_LIBS})
  if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(nordr-kompas-diag-gui PRIVATE -Wall -Wextra)
  endif()
  install(TARGETS nordr-kompas-diag-gui RUNTIME DESTINATION bin)
  message(STATUS "nordr-kompas-diag-gui bygges (SDL2 + SDL2_ttf fundet)")
else()
  message(STATUS "SDL2/SDL2_ttf ikke fundet — bygger kun CLI (nordr-kompas-diag)")
endif()
