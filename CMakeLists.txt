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

add_executable(nordr-kompas-diag
  src/main.cpp
  src/source.cpp
  src/guard.cpp
  src/diag.cpp
  src/sensord.cpp
  src/iio.cpp
  src/evdev.cpp
  src/scan.cpp
  src/live.cpp
)

if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
  target_compile_options(nordr-kompas-diag PRIVATE -Wall -Wextra -Wpedantic)
endif()
target_link_libraries(nordr-kompas-diag PRIVATE ${CMAKE_DL_LIBS})

install(TARGETS nordr-kompas-diag RUNTIME DESTINATION bin)

# GUI-variant til app-ikonet (lipstick understøtter ikke Terminal=true).
# Bygges kun når pkg-config finder sdl2 + SDL2_ttf (CI cross-build gør;
# lokalt uden SDL2 springes den over, CLI bygges altid).
find_package(PkgConfig QUIET)
if(PKG_CONFIG_FOUND)
  pkg_check_modules(SDL2 QUIET sdl2)
  pkg_check_modules(SDL2TTF QUIET SDL2_ttf)
endif()
if(SDL2_FOUND AND SDL2TTF_FOUND)
  add_executable(nordr-kompas-diag-gui src/gui_main.cpp)
  target_include_directories(nordr-kompas-diag-gui PRIVATE ${SDL2_INCLUDE_DIRS} ${SDL2TTF_INCLUDE_DIRS})
  target_link_directories(nordr-kompas-diag-gui PRIVATE ${SDL2_LIBRARY_DIRS} ${SDL2TTF_LIBRARY_DIRS})
  target_link_libraries(nordr-kompas-diag-gui PRIVATE ${SDL2_LIBRARIES} ${SDL2TTF_LIBRARIES})
  if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(nordr-kompas-diag-gui PRIVATE -Wall -Wextra)
  endif()
  install(TARGETS nordr-kompas-diag-gui RUNTIME DESTINATION bin)
  message(STATUS "nordr-kompas-diag-gui bygges (SDL2 + SDL2_ttf fundet)")
else()
  message(STATUS "sdl2/SDL2_ttf ikke fundet via pkg-config — bygger kun CLI (nordr-kompas-diag)")
endif()
