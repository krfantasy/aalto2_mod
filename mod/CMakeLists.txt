# The hook test stub is arm64 assembly.
enable_language(ASM)

# Everything that can be unit-tested goes into the static library aalto2mod_core. Only
# mod_main.cpp, the load constructor, is exclusive to the dylib.
add_library(aalto2mod_core STATIC
  src/log.cpp
  src/hooks.cpp
  src/params.cpp
  src/dsp.cpp
  src/osc_state.cpp
  src/probe.cpp
  src/voice.cpp
  src/core_hooks.cpp
  src/ui.cpp
  src/move_list.cpp
)
target_include_directories(aalto2mod_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_compile_options(aalto2mod_core PRIVATE -Wall -Wextra)

add_executable(aalto2mod_tests
  tests/test_main.cpp
  tests/log_tests.cpp
  tests/hooks_tests.cpp
  tests/hooks_test_stub.S
  tests/ml_types_tests.cpp
  tests/params_tests.cpp
  tests/move_list_tests.cpp
  tests/osc_state_tests.cpp
  tests/dsp_tests.cpp
  tests/ui_tests.cpp
)
target_link_libraries(aalto2mod_tests PRIVATE aalto2mod_core)
target_compile_options(aalto2mod_tests PRIVATE -Wall -Wextra)
set_target_properties(aalto2mod_tests PROPERTIES
  RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/mod/tests
)

# The injected library: build/libaalto2mod.dylib. The patched plugin loads it from its
# own directory through the install name, so it must not depend on where it was built.
add_library(aalto2mod SHARED
  src/mod_main.cpp
  src/hooks_arm64.S
)
target_link_libraries(aalto2mod PRIVATE aalto2mod_core)
target_compile_options(aalto2mod PRIVATE -Wall -Wextra)
set_target_properties(aalto2mod PROPERTIES
  LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}
  INSTALL_NAME_DIR "@loader_path"
  BUILD_WITH_INSTALL_NAME_DIR ON
)
# An ad hoc signature: macOS requires every arm64 binary to be signed to run.
add_custom_command(TARGET aalto2mod POST_BUILD
  COMMAND codesign -f -s - --timestamp=none $<TARGET_FILE:aalto2mod>
  VERBATIM
)
