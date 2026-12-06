# aalto2_harness: an offline VST3 host. It loads a bundle, lists its parameters,
# renders a note to a WAV file and analyses the result. It never opens an editor.

# The SDK's module loader for macOS, module_mac.mm, is Objective-C++.
enable_language(OBJCXX)

# SDK options: keep the configure fast. The plug-in examples are always off; the
# hosting examples (editorhost, audiohost, validator) stay switchable through the
# cache, e.g. -DSMTG_ENABLE_VST3_HOSTING_EXAMPLES=ON.
set(SMTG_ENABLE_VST3_PLUGIN_EXAMPLES OFF CACHE BOOL "Build VST 3 plug-in examples" FORCE)
set(SMTG_ENABLE_VST3_HOSTING_EXAMPLES OFF CACHE BOOL "Build VST 3 hosting examples")
set(SMTG_ENABLE_VSTGUI_SUPPORT OFF CACHE BOOL "Build VSTGUI support" FORCE)

if(NOT EXISTS ${VST3SDK_ROOT}/CMakeLists.txt)
    message(FATAL_ERROR
        "The VST3 SDK is not at '${VST3SDK_ROOT}'. Provide third_party/vst3sdk, or a "
        "cmake/vst3sdk.local.cmake with set(VST3SDK_ROOT ... CACHE PATH \"VST3 SDK root\").")
endif()

add_subdirectory(${VST3SDK_ROOT} ${CMAKE_BINARY_DIR}/vst3sdk EXCLUDE_FROM_ALL)

# Not in any SDK library: every sample compiles these itself (see validator/CMakeLists.txt).
set(HARNESS_SDK_SOURCES
    ${VST3SDK_ROOT}/public.sdk/source/common/memorystream.cpp
    ${VST3SDK_ROOT}/public.sdk/source/vst/hosting/module_mac.mm
)
set_source_files_properties(
    ${VST3SDK_ROOT}/public.sdk/source/vst/hosting/module_mac.mm PROPERTIES
    COMPILE_FLAGS "-fobjc-arc"
)

add_executable(aalto2_harness
    src/host.hpp
    src/host.cpp
    src/main.cpp
    src/wav.hpp
    src/analysis.hpp
    src/analysis.cpp
    ${HARNESS_SDK_SOURCES}
)
target_compile_features(aalto2_harness PRIVATE cxx_std_20)
target_compile_options(aalto2_harness PRIVATE -Wall -Wextra)
# sdk_hosting brings sdk_common and base. module_mac.mm uses CoreFoundation and Cocoa,
# the same frameworks the SDK's hosting samples link.
target_link_libraries(aalto2_harness PRIVATE sdk_hosting
    "-framework CoreFoundation" "-framework Cocoa")
set_target_properties(aalto2_harness PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/harness
)
