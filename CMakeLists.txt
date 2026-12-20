# deadblock - ReXGlue Recompiled Project
#
# The SDK package provides rexglue_project and the rexglue_setup_* functions.

cmake_minimum_required(VERSION 3.25)
project(deadblock LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if (REXSDK_DIR)
  add_subdirectory("${REXSDK_DIR}" rexglue-sdk)
else ()
  find_package(rexglue 0.15.0 REQUIRED CONFIG)
endif ()
rexglue_project(deadblock OUTPUT_DIR generated/default)

# Host sources. src/main.cpp stays on the executable.
set(DEADBLOCK_HOST_SOURCES src/deadblock_hooks.cpp src/netplay.cpp)

# OBJECT and never STATIC, an archive drops the REX_EXPORT symbols.
add_library(deadblock_common OBJECT ${DEADBLOCK_HOST_SOURCES})
rexglue_setup_host_library(deadblock_common)

if (WIN32)
  add_executable(deadblock WIN32 src/main.cpp src/deadblock.rc)
else ()
  add_executable(deadblock src/main.cpp)
endif ()

rexglue_setup_target(deadblock)
target_link_libraries(deadblock PRIVATE deadblock_common)
if (WIN32)
  target_link_libraries(deadblock PRIVATE ws2_32 gdiplus ole32)
  target_link_options(deadblock PRIVATE $<$<CONFIG:Release>:-Wl,/OPT:REF,/OPT:ICF>)
endif ()
