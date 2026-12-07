cmake_minimum_required(VERSION 3.21)
project(aalto2mod LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Everything built here is arm64, whatever the architecture of the shell that runs
# CMake: the mod patches the arm64 slice of the plugin and its hook stubs are arm64
# assembly. Without this a shell under Rosetta would build an x86_64 dylib for it. A
# plain variable on purpose: it shadows anything the cache holds, so it cannot be
# overridden from the command line.
set(CMAKE_OSX_ARCHITECTURES arm64)

add_subdirectory(mod)

# The VST3 SDK for the harness: a per-machine location in cmake/vst3sdk.local.cmake
# (never committed), otherwise the third_party/vst3sdk submodule.
if(EXISTS ${CMAKE_SOURCE_DIR}/cmake/vst3sdk.local.cmake)
    include(${CMAKE_SOURCE_DIR}/cmake/vst3sdk.local.cmake)
endif()
if(NOT VST3SDK_ROOT)
    set(VST3SDK_ROOT ${CMAKE_SOURCE_DIR}/third_party/vst3sdk)
endif()

add_subdirectory(harness)

# tools/loader_smoke: dlopens a bundle's Mach-O and resolves GetPluginFactory, so the
# Python tests can load the patched plugin in a child process.
add_executable(loader_smoke tools/loader_smoke.c)
target_compile_options(loader_smoke PRIVATE -Wall -Wextra)
set_target_properties(loader_smoke PROPERTIES
  RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}
)
