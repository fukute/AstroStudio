# AstroStudio core library + tests
# Used for the Windows (Visual Studio) port and for command-line testing on
# macOS / Linux. The macOS app itself is built with Package.swift (Xcode).
#
#   cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
#   cmake --build build --config Release
#   ctest --test-dir build -C Release --output-on-failure
#
# Windows:
#   Visual Studio "Open a local folder" → configuration "windows" (Ninja, any Visual Studio version), or
#   cmake --preset windows-vs2026 / windows-vs2022 → build/windows-vs20xx/AstroStudio.sln
#   (CMakePresets.json; LibRaw and zlib from vcpkg.json, Qt from QTDIR)
# The Qt app (Windows, Linux …) is in apps/qt (ASTRO_BUILD_APP, on when Qt 6 is found).
cmake_minimum_required(VERSION 3.16)
project(AstroStudio LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

option(ASTRO_WITH_LIBRAW "Enable camera RAW / DNG support via LibRaw" ON)
option(ASTRO_BUILD_TESTS "Build unit tests" ON)
option(ASTRO_BUILD_APP "Build the Qt app (apps/qt) when Qt 6 is found" ON)

file(GLOB_RECURSE ASTRO_CORE_SOURCES CONFIGURE_DEPENDS
     ${CMAKE_CURRENT_SOURCE_DIR}/Sources/AstroCore/*.cpp)

add_library(AstroCore STATIC ${ASTRO_CORE_SOURCES})
target_include_directories(AstroCore
    PUBLIC  ${CMAKE_CURRENT_SOURCE_DIR}/Sources/AstroCore/include
    PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/Sources/AstroCore)

if(MSVC)
    target_compile_options(AstroCore PRIVATE /utf-8 /W3)
    # M_PI …, no min/max macros from windows.h, the C runtime without its "unsafe" warnings
    target_compile_definitions(AstroCore PUBLIC _USE_MATH_DEFINES NOMINMAX PRIVATE _CRT_SECURE_NO_WARNINGS)
    # parallel compilation in Visual Studio
    target_compile_options(AstroCore PRIVATE /MP /bigobj)
endif()
if(WIN32)
    target_link_libraries(AstroCore PUBLIC ws2_32)   # INDI (network cameras)
endif()
if(NOT MSVC)
    target_compile_options(AstroCore PRIVATE -Wall -Wextra)
endif()

find_package(Threads REQUIRED)
target_link_libraries(AstroCore PUBLIC Threads::Threads)

# zlib: ZIP (Deflate) compressed TIFF (Windows: vcpkg install zlib)
find_package(ZLIB QUIET)
if(ZLIB_FOUND)
    target_link_libraries(AstroCore PRIVATE ZLIB::ZLIB)
    target_compile_definitions(AstroCore PRIVATE ASTRO_HAVE_ZLIB)
else()
    message(WARNING "zlib not found: ZIP compressed TIFF files cannot be read")
endif()

# LibRaw built from source by tools/build_libraw.sh (static, used first when it is there)
set(ASTRO_LIBRAW_DIR "${CMAKE_CURRENT_SOURCE_DIR}/ThirdParty/LibRaw" CACHE PATH "LibRaw built by tools/build_libraw.sh")

if(ASTRO_WITH_LIBRAW)
    find_package(libraw CONFIG QUIET)          # vcpkg
    if(EXISTS "${ASTRO_LIBRAW_DIR}/lib/libraw_r.a")
        target_include_directories(AstroCore PRIVATE "${ASTRO_LIBRAW_DIR}/include")
        target_link_libraries(AstroCore PRIVATE "${ASTRO_LIBRAW_DIR}/lib/libraw_r.a")
        if(ZLIB_FOUND)
            target_link_libraries(AstroCore PRIVATE ZLIB::ZLIB)
        endif()
        target_compile_definitions(AstroCore PRIVATE ASTRO_HAVE_LIBRAW)
        message(STATUS "LibRaw: ${ASTRO_LIBRAW_DIR} (tools/build_libraw.sh)")
    elseif(TARGET libraw::raw_r)
        target_link_libraries(AstroCore PRIVATE libraw::raw_r)
        target_compile_definitions(AstroCore PRIVATE ASTRO_HAVE_LIBRAW)
        message(STATUS "LibRaw: vcpkg libraw::raw_r")
    else()
        find_package(PkgConfig QUIET)
        if(PKG_CONFIG_FOUND)
            pkg_check_modules(LIBRAW QUIET IMPORTED_TARGET libraw_r)
        endif()
        if(LIBRAW_FOUND)
            target_link_libraries(AstroCore PRIVATE PkgConfig::LIBRAW)
            target_compile_definitions(AstroCore PRIVATE ASTRO_HAVE_LIBRAW)
            message(STATUS "LibRaw: pkg-config ${LIBRAW_VERSION}")
        else()
            message(WARNING "LibRaw not found: building without camera RAW support (FITS only)")
        endif()
    endif()
endif()

if(ASTRO_BUILD_TESTS)
    enable_testing()
    add_executable(core_tests Tests/CoreTests/core_tests.cpp)
    target_link_libraries(core_tests PRIVATE AstroCore)
    target_include_directories(core_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/Sources/AstroCore
                                                  ${CMAKE_CURRENT_SOURCE_DIR}/Tests/CoreTests)
    if(MSVC)
        target_compile_options(core_tests PRIVATE /utf-8)
    endif()
    add_test(NAME core_tests COMMAND core_tests)

    # large-count test: stack_stress [N] [width] [height] [workdir]
    add_executable(stack_stress Tests/CoreTests/stack_stress.cpp)
    target_link_libraries(stack_stress PRIVATE AstroCore)
    target_include_directories(stack_stress PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/Sources/AstroCore
                                                    ${CMAKE_CURRENT_SOURCE_DIR}/Tests/CoreTests)
    if(MSVC)
        target_compile_options(stack_stress PRIVATE /utf-8)
    endif()
    # every process through the paths of the app (full image / detail crop / preview / masks / RAW):
    # consistency_check [component id filter]
    add_executable(consistency_check Tests/CoreTests/consistency_check.cpp)
    target_link_libraries(consistency_check PRIVATE AstroCore)
    target_include_directories(consistency_check PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/Sources/AstroCore
                                                         ${CMAKE_CURRENT_SOURCE_DIR}/Tests/CoreTests)
    if(MSVC)
        target_compile_options(consistency_check PRIVATE /utf-8)
    endif()
    add_test(NAME stack_stress_small COMMAND stack_stress 40 640 480)
    add_test(NAME stack_align_small COMMAND stack_stress stack 30 800 600)
endif()

# the app (Qt 6): Windows, Linux …
if(ASTRO_BUILD_APP)
    find_package(Qt6 6.4 QUIET COMPONENTS Quick QuickControls2 Concurrent)
    if(Qt6_FOUND)
        add_subdirectory(apps/qt)
        message(STATUS "Qt app: Qt ${Qt6_VERSION}")
    else()
        message(STATUS "Qt app: not built (Qt 6 not found; set CMAKE_PREFIX_PATH to the Qt folder)")
    endif()
endif()
