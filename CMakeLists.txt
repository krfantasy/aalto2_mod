cmake_minimum_required(VERSION 3.21)
project(aalto2mod LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_subdirectory(mod)

# tools/loader_smoke: dlopens a bundle's Mach-O and resolves GetPluginFactory, so the
# Python tests can load the patched plugin in a child process.
add_executable(loader_smoke tools/loader_smoke.c)
target_compile_options(loader_smoke PRIVATE -Wall -Wextra)
set_target_properties(loader_smoke PROPERTIES
  RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}
)
