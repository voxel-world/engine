cmake_minimum_required(VERSION 4.0)

if(CMAKE_VERSION VERSION_LESS 4.1)
    set(CMAKE_EXPERIMENTAL_CXX_IMPORT_STD "a9e1cf81-9932-4810-974b-6eccaf14e457")
elseif(CMAKE_VERSION VERSION_LESS 4.3)
    set(CMAKE_EXPERIMENTAL_CXX_IMPORT_STD "d0edc3af-4c50-42ea-a356-e2862fe7a444")
elseif(CMAKE_VERSION VERSION_LESS 4.4)
    set(CMAKE_EXPERIMENTAL_CXX_IMPORT_STD "451f2fe2-a8a2-47c3-bc32-94786d8fc91b")
elseif(CMAKE_VERSION VERSION_LESS 4.5)
    set(CMAKE_EXPERIMENTAL_CXX_IMPORT_STD "f35a9ac6-8463-4d38-8eec-5d6008153e7d")
else()
    message(FATAL_ERROR
        "CMake ${CMAKE_VERSION} is newer than the `import std` gate table in this file. "
        "Take the activation value from the `import std` section of "
        "Help/dev/experimental.rst shipped with this CMake and add a branch above.")
endif()

option(VW_BUILD_GFX "Build the window, Vulkan renderer and graphical components" ON)
option(VW_BUILD_NET "Build the networking component of core" ON)
option(VW_BUILD_GAME "Build game simulation" ON)
option(VW_BUILD_GAME_CLIENT "Build the client presentation of game" ${VW_BUILD_GFX})

option(VW_BUILD_APPS "Build applications" ON)
list(REMOVE_ITEM VCPKG_MANIFEST_FEATURES gfx image)
if(VW_BUILD_APPS OR VW_BUILD_GFX)
    list(APPEND VCPKG_MANIFEST_FEATURES image)
endif()
if(VW_BUILD_GFX)
    list(APPEND VCPKG_MANIFEST_FEATURES gfx)
endif()

project(voxelworld LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
list(APPEND CMAKE_MODULE_PATH ${CMAKE_SOURCE_DIR}/cmake)

if(NOT CMAKE_GENERATOR MATCHES "Ninja")
    message(FATAL_ERROR
        "Generator '${CMAKE_GENERATOR}' cannot build C++ modules with `import std`; "
        "configure with -G Ninja")
endif()

option(VW_AVX2 "Build for processors with AVX2 and FMA" ON)
if(VW_AVX2)
    if(CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC")
        add_compile_options(/arch:AVX2)
    else()
        add_compile_options(-mavx2 -mfma)
    endif()
endif()

if(CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC")
    string(APPEND CMAKE_CXX_FLAGS " /utf-8")
else()
    add_compile_options(-ffp-contract=off)
endif()

include(vw_std_module)
include(vw_warnings)
include(vw_vulkan_module)

option(VW_BUILD_TESTS "Build unit tests" ON)

option(VW_BUILD_FUZZERS "Build libFuzzer targets for the asset parsers" OFF)

if(VW_BUILD_FUZZERS AND NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    message(FATAL_ERROR "VW_BUILD_FUZZERS needs Clang: libFuzzer ships with it and nothing else")
endif()



enable_testing()

add_subdirectory(engine)

if(VW_BUILD_APPS)
    add_subdirectory(apps)
endif()

if(VW_BUILD_TESTS)
    add_subdirectory(tests)
endif()

if(VW_BUILD_FUZZERS)
    add_subdirectory(tests/fuzz)
endif()
