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
# The Qt app (Windows, Linux …) is in apps/qt (ASTRO_BUILD_APP; on Windows Qt 6 is required, -DASTRO_BUILD_APP=OFF
# builds only the core and the tests).
cmake_minimum_required(VERSION 3.21)
project(AstroStudio LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Compilers at a time: as many as the memory holds (a source with Qt takes 1-1.5 GB in the compiler; MSVC stops
# with C1060 "out of heap space" when ten run at once on an 8 GB PC). 2 GB each, at most the logical cores.
# Ninja: a job pool; Visual Studio solutions: /MP<n>.
cmake_host_system_information(RESULT ASTRO_MEMORY_MB QUERY TOTAL_PHYSICAL_MEMORY)
cmake_host_system_information(RESULT ASTRO_CORES QUERY NUMBER_OF_LOGICAL_CORES)
math(EXPR ASTRO_JOBS_BY_MEMORY "${ASTRO_MEMORY_MB} / 2048")
if(ASTRO_JOBS_BY_MEMORY LESS 1)
    set(ASTRO_JOBS_BY_MEMORY 1)
endif()
if(ASTRO_CORES GREATER 0 AND ASTRO_JOBS_BY_MEMORY GREATER ASTRO_CORES)
    set(ASTRO_JOBS_BY_MEMORY ${ASTRO_CORES})
endif()
set(ASTRO_COMPILE_JOBS "${ASTRO_JOBS_BY_MEMORY}" CACHE STRING
    "Compilers at a time (default: one per 2 GB of memory, at most the logical cores)")
if(CMAKE_GENERATOR MATCHES "Ninja")
    set_property(GLOBAL APPEND PROPERTY JOB_POOLS astro_compile=${ASTRO_COMPILE_JOBS})
    set(CMAKE_JOB_POOL_COMPILE astro_compile)
endif()
message(STATUS "Compilers at a time: ${ASTRO_COMPILE_JOBS} (memory ${ASTRO_MEMORY_MB} MB, ${ASTRO_CORES} cores)")

# Ninja learns which headers a source uses from the "Note: including file:" lines of cl /showIncludes. A Visual
# Studio in another language prints them translated ("メモ: インクルード ファイル:") and in a code page Ninja may not
# match: then a changed header rebuilds nothing that uses it, old objects with another layout of a class stay, and
# the program crashes (at start: as_pipeline_create). The presets set VSLANG=1033 (English output of cl).
set(_astro_show_includes "${CMAKE_CXX_CL_SHOWINCLUDES_PREFIX}${CMAKE_CL_SHOWINCLUDES_PREFIX}")
if(MSVC AND CMAKE_GENERATOR MATCHES "Ninja" AND _astro_show_includes MATCHES "[^ -~]")
    message(WARNING "cl prints /showIncludes in another language (${_astro_show_includes}): Ninja may not "
                    "rebuild the sources of a changed header, and the program can crash. Configure again with the "
                    "environment variable VSLANG=1033 (the presets of CMakePresets.json set it), after deleting the "
                    "CMake cache (Visual Studio: Project > Delete Cache and Reconfigure).")
endif()

# Android, iPhone / iPad: the Qt app (apps/qt) with Qt for Android / iOS (qt-cmake); no tests (they run on the
# computer), no OpenCL, LibRaw built from its source with the app
if(ANDROID OR IOS)
    set(ASTRO_MOBILE ON)
else()
    set(ASTRO_MOBILE OFF)
endif()
option(ASTRO_WITH_LIBRAW "Enable camera RAW / DNG support via LibRaw" ON)
if(ASTRO_MOBILE)
    option(ASTRO_BUILD_TESTS "Build unit tests" OFF)
else()
    option(ASTRO_BUILD_TESTS "Build unit tests" ON)
endif()
# LibRaw compiled from its source (downloaded from GitHub at configure time): Android and iOS (nothing else has it
# for them); elsewhere tools/build_libraw.sh, vcpkg or the system's
option(ASTRO_LIBRAW_FROM_SOURCE "Build LibRaw from its source with the project (Android, iOS)" ${ASTRO_MOBILE})
option(ASTRO_BUILD_APP "Build the Qt app (apps/qt): required on Windows, when Qt 6 is found elsewhere" ON)

# Visual Studio: the tests and the generated helper targets in folders of the solution
set_property(GLOBAL PROPERTY USE_FOLDERS ON)
set_property(GLOBAL PROPERTY AUTOGEN_TARGETS_FOLDER "QtInternalTargets")
set(QT_TARGETS_FOLDER "QtInternalTargets")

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
    # parallel compilation in Visual Studio (as many as the memory holds; Ninja: the job pool above)
    target_compile_options(AstroCore PRIVATE /MP${ASTRO_COMPILE_JOBS} /bigobj)
endif()
if(WIN32)
    target_link_libraries(AstroCore PUBLIC ws2_32 ole32 oleaut32 advapi32 user32)   # INDI, Alpaca (network cameras); ASCOM (COM)
endif()
# GPU: Metal on macOS (Xcode / Package.swift), OpenCL on Windows and Linux (gpu/GpuOpenCL.cpp: the library of the
# graphics driver is loaded at run time, nothing to link)
option(ASTRO_WITH_OPENCL "GPU processing with OpenCL (Windows, Linux)" ON)
if(ASTRO_WITH_OPENCL AND NOT APPLE AND NOT ANDROID)
    target_compile_definitions(AstroCore PRIVATE ASTRO_HAVE_OPENCL)
    target_link_libraries(AstroCore PUBLIC ${CMAKE_DL_LIBS})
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

if(ASTRO_WITH_LIBRAW AND ASTRO_LIBRAW_FROM_SOURCE)
    # LibRaw's own sources (as libraw_r of its Makefile.dist: thread-safe; the *_ph.cpp files are parts of others)
    include(FetchContent)
    set(ASTRO_LIBRAW_VERSION "0.22.3" CACHE STRING "LibRaw version built from source")
    FetchContent_Declare(astro_libraw
        URL "https://github.com/LibRaw/LibRaw/archive/refs/tags/${ASTRO_LIBRAW_VERSION}.tar.gz"
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
    FetchContent_GetProperties(astro_libraw)
    if(NOT astro_libraw_POPULATED)
        # (LibRaw has no CMakeLists.txt of its own: only its files are needed)
        if(CMAKE_VERSION VERSION_GREATER_EQUAL 3.28)
            FetchContent_MakeAvailable(astro_libraw)
        else()
            FetchContent_Populate(astro_libraw)
        endif()
    endif()
    file(GLOB_RECURSE _astro_libraw_sources "${astro_libraw_SOURCE_DIR}/src/*.cpp")
    list(FILTER _astro_libraw_sources EXCLUDE REGEX "_ph\\.cpp$")
    add_library(astro_libraw STATIC ${_astro_libraw_sources})
    target_include_directories(astro_libraw PUBLIC "${astro_libraw_SOURCE_DIR}")
    target_compile_definitions(astro_libraw PUBLIC LIBRAW_NODLL)
    if(ZLIB_FOUND)
        target_compile_definitions(astro_libraw PRIVATE USE_ZLIB)
        target_link_libraries(astro_libraw PRIVATE ZLIB::ZLIB)
    endif()
    if(MSVC)
        target_compile_options(astro_libraw PRIVATE /w /utf-8)
    else()
        target_compile_options(astro_libraw PRIVATE -w)
    endif()
    target_link_libraries(astro_libraw PUBLIC Threads::Threads)
    target_link_libraries(AstroCore PRIVATE astro_libraw)
    target_compile_definitions(AstroCore PRIVATE ASTRO_HAVE_LIBRAW)
    message(STATUS "LibRaw: ${ASTRO_LIBRAW_VERSION} built from source (${astro_libraw_SOURCE_DIR})")
elseif(ASTRO_WITH_LIBRAW)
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
    # a stand-in for Player One's SDK library, which the tests load like the real one
    add_library(fake_playerone MODULE Tests/FakeSdk/FakePlayerOneCamera.cpp)
    add_dependencies(core_tests fake_playerone)
    target_compile_definitions(core_tests PRIVATE ASTRO_FAKE_PLAYERONE="$<TARGET_FILE:fake_playerone>")
    set_target_properties(fake_playerone PROPERTIES FOLDER "Tests")
    # the same for QHY, SVBONY and ToupTek (one of its brands): with the names of the real libraries, in one folder
    foreach(_sdk IN ITEMS "qhyccd|FakeQhyccd" "SVBCameraSDK|FakeSvbCamera" "ogmacam|FakeToupcam")
        string(REPLACE "|" ";" _sdk "${_sdk}")
        list(GET _sdk 0 _library)
        list(GET _sdk 1 _source)
        add_library(fake_${_library} MODULE Tests/FakeSdk/${_source}.cpp)
        add_dependencies(core_tests fake_${_library})
        if(MSVC)
            target_compile_options(fake_${_library} PRIVATE /utf-8)
            target_compile_definitions(fake_${_library} PRIVATE _CRT_SECURE_NO_WARNINGS)
        else()
            find_package(Threads REQUIRED)
            target_link_libraries(fake_${_library} PRIVATE Threads::Threads)
        endif()
        set_target_properties(fake_${_library} PROPERTIES FOLDER "Tests" OUTPUT_NAME ${_library}
            LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/fakesdk/$<0:>" RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/fakesdk/$<0:>")
        if(WIN32)
            set_target_properties(fake_${_library} PROPERTIES PREFIX "")
        elseif(APPLE)
            set_target_properties(fake_${_library} PROPERTIES SUFFIX ".dylib")
        endif()
    endforeach()
    target_compile_definitions(core_tests PRIVATE ASTRO_FAKE_SDKS="$<TARGET_FILE_DIR:fake_qhyccd>")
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
    set_target_properties(core_tests stack_stress consistency_check PROPERTIES FOLDER "Tests")
    add_test(NAME stack_stress_small COMMAND stack_stress 40 640 480)
    add_test(NAME stack_align_small COMMAND stack_stress stack 30 800 600)
endif()

# the app (Qt 6): Windows, Linux …
if(ASTRO_BUILD_APP)
    set(_astro_qt_components Quick QuickControls2 Concurrent)
    set(_astro_qt_note "")
    # QTDIR: the folder of Qt for this compiler ("…\bin" is accepted too). With Visual Studio, Qt for MinGW cannot be
    # used (another C++ ABI): it is skipped with a note instead of failing later at link time
    if(DEFINED ENV{QTDIR} AND NOT "$ENV{QTDIR}" STREQUAL "")
        file(TO_CMAKE_PATH "$ENV{QTDIR}" _astro_qtdir)
        string(REGEX REPLACE "/+$" "" _astro_qtdir "${_astro_qtdir}")
        if(_astro_qtdir MATCHES "/[Bb][Ii][Nn]$")
            get_filename_component(_astro_qtdir "${_astro_qtdir}" DIRECTORY)
        endif()
        string(TOLOWER "${_astro_qtdir}" _astro_qtdir_lower)
        if(MSVC AND _astro_qtdir_lower MATCHES "mingw")
            set(_astro_qt_note "QTDIR is Qt for MinGW (${_astro_qtdir}): Visual Studio (MSVC) cannot use it.\n")
        else()
            list(PREPEND CMAKE_PREFIX_PATH "${_astro_qtdir}")
        endif()
    endif()
    find_package(Qt6 6.4 QUIET COMPONENTS ${_astro_qt_components})
    set(_astro_qt_reason "${Qt6_NOT_FOUND_MESSAGE}")
    set(_astro_qt_looked "")
    # Windows: otherwise the newest Qt for MSVC of the Qt installer (C:\Qt\6.x.y\msvc20xx_64)
    if(NOT Qt6_FOUND AND WIN32 AND CMAKE_SIZEOF_VOID_P EQUAL 8)
        file(GLOB _astro_qt_dirs LIST_DIRECTORIES true "C:/Qt/6.*/*" "$ENV{USERPROFILE}/Qt/6.*/*")
        list(SORT _astro_qt_dirs COMPARE NATURAL ORDER DESCENDING)
        foreach(_astro_qt_dir IN LISTS _astro_qt_dirs)
            get_filename_component(_astro_qt_kit "${_astro_qt_dir}" NAME)
            string(TOLOWER "${_astro_qt_kit}" _astro_qt_kit)
            if(NOT IS_DIRECTORY "${_astro_qt_dir}")
                continue()
            elseif(_astro_qt_kit MATCHES "mingw")
                list(APPEND _astro_qt_looked "  ${_astro_qt_dir}: Qt for MinGW, not usable with Visual Studio")
            elseif(NOT _astro_qt_kit MATCHES "^msvc20[0-9][0-9]_64$")
                continue()  # ARM64, Android, WebAssembly, sources …
            elseif(EXISTS "${_astro_qt_dir}/lib/cmake/Qt6/Qt6Config.cmake")
                unset(Qt6_NOT_FOUND_MESSAGE)
                set(Qt6_DIR "${_astro_qt_dir}/lib/cmake/Qt6" CACHE PATH "Qt 6 (found in the Qt installer's folder)" FORCE)
                find_package(Qt6 6.4 QUIET COMPONENTS ${_astro_qt_components})
                if(Qt6_FOUND)
                    message(STATUS "Qt app: using ${_astro_qt_dir} (set QTDIR to use another Qt)")
                    break()
                endif()
                list(APPEND _astro_qt_looked "  ${_astro_qt_dir}: ${Qt6_NOT_FOUND_MESSAGE}")
            else()
                list(APPEND _astro_qt_looked "  ${_astro_qt_dir}: no lib/cmake/Qt6/Qt6Config.cmake")
            endif()
        endforeach()
    endif()
    if(Qt6_FOUND)
        add_subdirectory(apps/qt)
        message(STATUS "Qt app: Qt ${Qt6_VERSION} (${Qt6_DIR})")
    elseif(WIN32)
        # On Windows the app is what Visual Studio is opened for: stop with the reason instead of quietly building
        # only the core and the tests
        if(_astro_qt_reason STREQUAL "")
            set(_astro_qt_reason "no Qt6Config.cmake in QTDIR / CMAKE_PREFIX_PATH")
        endif()
        if(_astro_qt_looked STREQUAL "")
            set(_astro_qt_looked "  (no C:/Qt/6.*/msvc20*_64 folder)")
        endif()
        string(REPLACE ";" "\n" _astro_qt_looked "${_astro_qt_looked}")
        message(FATAL_ERROR
            "Qt 6 for MSVC (6.4 or later, 64-bit) was not found, so AstroStudio.exe cannot be built.\n"
            "${_astro_qt_note}"
            "  QTDIR = $ENV{QTDIR}\n"
            "  CMAKE_PREFIX_PATH = ${CMAKE_PREFIX_PATH}\n"
            "  reason: ${_astro_qt_reason}\n"
            "Qt in the Qt installer's folders:\n${_astro_qt_looked}\n"
            "Add \"MSVC 2022 64-bit\" to your Qt version with the Qt Maintenance Tool (Qt for MinGW does not work with "
            "Visual Studio), set the environment variable QTDIR to that folder (e.g. C:/Qt/6.12.1/msvc2022_64) or remove "
            "QTDIR, restart Visual Studio and use Project > Delete Cache and Reconfigure. To build only the core and the "
            "tests, configure with -DASTRO_BUILD_APP=OFF.")
    else()
        message(STATUS "Qt app: not built (Qt 6 not found; set CMAKE_PREFIX_PATH to the Qt folder)")
    endif()
endif()
