# MilkDrop presets, native (docs/milkdrop-design.md, route B).
#   reforce_milk        the expression language (milk/Eel), the .milk file reader (milk/PresetFile), the preset's
#                       CPU side per frame (milk/Preset: per-frame and per-vertex code, waves, shapes) and the audio
#                       values presets read (milk/MilkAudio). Pure C++, no Metal.
#   reforce_milk_tests  unit tests (language, file reader, preset evaluation)
#   reforce-milk        offline renderer: a preset + an audio file -> PNG frames (render/MilkPipeline); no window,
#                       no Syphon
# Included from the top-level CMakeLists.txt after ReforceEngine.cmake.

# The warp and composite shaders: HLSL -> GLSL (hlslparser, MIT, vendored as projectM ships it) -> SPIR-V (glslang)
# -> MSL (SPIRV-Cross). Both Khronos projects are built static, without their tools, tests or SPIRV-Tools.
include(FetchContent)
set(ENABLE_OPT OFF CACHE BOOL "" FORCE)
set(ENABLE_GLSLANG_BINARIES OFF CACHE BOOL "" FORCE)
set(ENABLE_HLSL OFF CACHE BOOL "" FORCE)
set(ENABLE_SPVREMAPPER OFF CACHE BOOL "" FORCE)
set(GLSLANG_TESTS OFF CACHE BOOL "" FORCE)
set(GLSLANG_ENABLE_INSTALL OFF CACHE BOOL "" FORCE)
set(BUILD_EXTERNAL OFF CACHE BOOL "" FORCE)
FetchContent_Declare(glslang
    GIT_REPOSITORY https://github.com/KhronosGroup/glslang.git
    GIT_TAG        d1af4663be4afac702c852479b233a93272165b9  # vulkan-sdk-1.4.370.0
    EXCLUDE_FROM_ALL
)
set(SPIRV_CROSS_CLI OFF CACHE BOOL "" FORCE)
set(SPIRV_CROSS_ENABLE_TESTS OFF CACHE BOOL "" FORCE)
set(SPIRV_CROSS_ENABLE_HLSL OFF CACHE BOOL "" FORCE)
set(SPIRV_CROSS_ENABLE_CPP OFF CACHE BOOL "" FORCE)
set(SPIRV_CROSS_ENABLE_REFLECT OFF CACHE BOOL "" FORCE)
set(SPIRV_CROSS_ENABLE_C_API OFF CACHE BOOL "" FORCE)
set(SPIRV_CROSS_ENABLE_UTIL OFF CACHE BOOL "" FORCE)
set(SPIRV_CROSS_SKIP_INSTALL ON CACHE BOOL "" FORCE)
set(SPIRV_CROSS_STATIC ON CACHE BOOL "" FORCE)
set(SPIRV_CROSS_SHARED OFF CACHE BOOL "" FORCE)
FetchContent_Declare(spirv_cross
    GIT_REPOSITORY https://github.com/KhronosGroup/SPIRV-Cross.git
    GIT_TAG        9386697ee5848b5244ebd39009568822a9d915bb  # vulkan-sdk-1.4.370.0
    EXCLUDE_FROM_ALL
)
FetchContent_MakeAvailable(glslang spirv_cross)

add_library(hlslparser STATIC
    third_party/hlslparser/src/CodeWriter.cpp
    third_party/hlslparser/src/Engine.cpp
    third_party/hlslparser/src/GLSLGenerator.cpp
    third_party/hlslparser/src/HLSLParser.cpp
    third_party/hlslparser/src/HLSLTokenizer.cpp
    third_party/hlslparser/src/HLSLTree.cpp
)
target_include_directories(hlslparser PUBLIC third_party/hlslparser/src)
target_compile_options(hlslparser PRIVATE -w)

add_library(reforce_milk STATIC
    src/milk/Eel.cpp
    src/milk/PresetFile.cpp
    src/milk/MilkAudio.cpp
    src/milk/Preset.cpp
    src/milk/MilkShader.cpp
    src/milk/MilkNoise.cpp
)
target_include_directories(reforce_milk PUBLIC src)
target_compile_options(reforce_milk PRIVATE ${REFORCE_WARNINGS})
target_link_libraries(reforce_milk PRIVATE hlslparser glslang::glslang glslang::glslang-default-resource-limits
    spirv-cross-msl spirv-cross-glsl spirv-cross-core)

if(REFORCE_BUILD_TESTS)
    add_executable(reforce_milk_tests tests/test_main.cpp tests/test_milk_eel.cpp tests/test_milk_corpus.cpp tests/test_milk_preset.cpp tests/test_milk_shader.cpp)
    target_compile_options(reforce_milk_tests PRIVATE ${REFORCE_WARNINGS})
    target_link_libraries(reforce_milk_tests PRIVATE reforce_milk doctest::doctest)
    add_test(NAME reforce_milk_tests COMMAND reforce_milk_tests)
endif()

# The GPU side lives with the other passes; the offline renderer uses it.
target_sources(reforce_render PRIVATE src/render/MilkPipeline.cpp src/render/MilkMix.cpp)
# The app's MilkDrop layer.
target_sources(reforce PRIVATE src/app/MilkLayer.cpp)
target_link_libraries(reforce_render PUBLIC reforce_milk)
add_executable(reforce-milk tools/milk_render.cpp)
target_compile_options(reforce-milk PRIVATE ${REFORCE_WARNINGS})
target_link_libraries(reforce-milk PRIVATE reforce_render reforce_audio)

add_executable(reforce-milk-shaders tools/milk_shaders.cpp)
target_compile_options(reforce-milk-shaders PRIVATE ${REFORCE_WARNINGS})
target_link_libraries(reforce-milk-shaders PRIVATE reforce_render)

# Screening: every preset rendered offline and measured (black, static, flat, flashing, broken, slow).
add_executable(reforce-milk-screen tools/milk_screen.cpp)
target_compile_options(reforce-milk-screen PRIVATE ${REFORCE_WARNINGS})
target_link_libraries(reforce-milk-screen PRIVATE reforce_render reforce_audio)
