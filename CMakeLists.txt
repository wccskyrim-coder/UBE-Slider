cmake_minimum_required(VERSION 3.21)
project(UBESlider VERSION 0.2.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# nifly: NIF read/write, GPL-3 (the reason this project is GPL-3). Its own tests stay out.
add_subdirectory(extern/nifly EXCLUDE_FROM_ALL)
find_package(nanoflann CONFIG REQUIRED)
find_package(tinyxml2 CONFIG REQUIRED)

add_library(ubeconv STATIC
    core/ubeconv.h
    core/Formats.cpp
    core/Interp.cpp
    core/Mesh.cpp
    core/Softbody.cpp
    core/Convert.cpp
    core/Compare.cpp
    core/UVMatch.cpp
    core/Figure.cpp
    core/HeadFit.cpp
    plugin/Logic.cpp
    plugin/Pipeline.cpp
)
target_include_directories(ubeconv PUBLIC core plugin)
target_link_libraries(ubeconv PUBLIC nifly PRIVATE nanoflann::nanoflann tinyxml2::tinyxml2)

enable_testing()
add_executable(ubeconv-tests
    tests/check.h
    tests/main.cpp
    tests/test_formats.cpp
    tests/test_interp.cpp
    tests/test_mesh.cpp
    tests/test_convert.cpp
    tests/test_logic.cpp
    tests/test_pipeline.cpp
    tests/test_uvmatch.cpp
    tests/test_figure.cpp
    tests/test_headfit.cpp
)
target_link_libraries(ubeconv-tests PRIVATE ubeconv)
add_test(NAME ubeconv-tests COMMAND ubeconv-tests)

add_executable(ubeconv-cli cli/main.cpp cli/dryrun.cpp cli/prebuild.cpp cli/morphs.cpp cli/softbody.cpp)
target_link_libraries(ubeconv-cli PRIVATE ubeconv tinyxml2::tinyxml2)
if (MSVC)
    target_compile_options(ubeconv-cli PRIVATE /permissive- /Zc:preprocessor /utf-8)
    target_link_options(ubeconv-cli PRIVATE /PDBALTPATH:%_PDB%)
endif()

if (MSVC)
    foreach(t ubeconv ubeconv-tests)
        target_compile_options(${t} PRIVATE /permissive- /Zc:preprocessor /utf-8)
    endforeach()
    # Privacy: keep the build path (which contains the user folder) out of every binary.
    target_link_options(ubeconv-tests PRIVATE /PDBALTPATH:%_PDB%)
endif()

# CommonLibSSE-NG from source (alandtse fork): the vcpkg port cannot run Skyrim 1.7.
set(BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(SKSE_SUPPORT_XBYAK OFF CACHE BOOL "" FORCE)
add_subdirectory(extern/CommonLibSSE-NG)
get_target_property(COMMONLIB_SRC_DIR CommonLibSSE SOURCE_DIR)
include(${COMMONLIB_SRC_DIR}/cmake/CommonLibSSE.cmake)
find_path(SIMPLEINI_INCLUDE_DIRS "SimpleIni.h" REQUIRED)

add_commonlibsse_plugin(
    UBESlider
    AUTHOR "dstNr"
    SOURCES
        plugin/ArmorSelect.cpp
        plugin/ArmorSelect.h
        plugin/AutoConvert.cpp
        plugin/AutoConvert.h
        plugin/BodySwap.cpp
        plugin/BodySwap.h
        plugin/Eyes.cpp
        plugin/Figure.cpp
        plugin/Figure.h
        plugin/GameFiles.cpp
        plugin/GameFiles.h
        plugin/HeadFit.cpp
        plugin/HeadFit.h
        plugin/Hook.h
        plugin/main.cpp
        plugin/PCH.h
        plugin/RaceEvents.cpp
        plugin/RaceEvents.h
        plugin/Records.cpp
        plugin/Records.h
        plugin/Seh.h
        plugin/Skee.cpp
        plugin/Skee.h
        plugin/State.cpp
        plugin/State.h
        plugin/TintSwap.cpp
        plugin/TintSwap.h
)
target_compile_features(UBESlider PRIVATE cxx_std_23)
target_link_libraries(UBESlider PRIVATE ubeconv)
target_include_directories(UBESlider PRIVATE plugin ${SIMPLEINI_INCLUDE_DIRS})
target_precompile_headers(UBESlider PRIVATE plugin/PCH.h)
target_compile_definitions(UBESlider PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
if (MSVC)
    target_compile_options(UBESlider PRIVATE /permissive- /Zc:preprocessor /utf-8)
    target_link_options(UBESlider PRIVATE /PDBALTPATH:%_PDB%)
endif()