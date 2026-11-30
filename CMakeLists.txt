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
