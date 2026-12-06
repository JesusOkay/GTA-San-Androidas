cmake_minimum_required(VERSION 3.28)

if(CMAKE_HOST_APPLE)
    set(CMAKE_OSX_DEPLOYMENT_TARGET "26.0" CACHE STRING "Minimum macOS version")
    set(CMAKE_OSX_ARCHITECTURES "arm64" CACHE STRING "Target architecture")
endif()

project(MacAndreas VERSION 0.0.1 LANGUAGES C CXX)

if(APPLE AND NOT CMAKE_SYSTEM_PROCESSOR STREQUAL "arm64")
    message(FATAL_ERROR "The macOS game host builds only on Apple Silicon")
endif()
if(ANDROID AND NOT ANDROID_ABI STREQUAL "arm64-v8a")
    message(FATAL_ERROR "The Android game host builds only for arm64-v8a")
endif()
if(NOT APPLE AND NOT ANDROID AND NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
    message(FATAL_ERROR "Conversion tools build on Apple Silicon macOS and Linux")
endif()

set(CMAKE_CXX_STANDARD 23)
# No C++20 modules here; skip the clang-scan-deps pass (absent on stock CI clang).
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

set(MACANDREAS_GAME_DIR "${CMAKE_SOURCE_DIR}/gamefiles/Grand Theft Auto San Andreas"
    CACHE PATH "Local game directory used by tests that need the user's own gta_sa.exe")

set(MACANDREAS_LLVM_MAJOR 22 CACHE STRING "LLVM major version used by Remill and lifted code")
if(APPLE)
    set(MA_LLVM_PREFIX_DEFAULT "/opt/homebrew/opt/llvm@${MACANDREAS_LLVM_MAJOR}")
else()
    set(MA_LLVM_PREFIX_DEFAULT "/usr")
endif()
set(MACANDREAS_LLVM_PREFIX "${MA_LLVM_PREFIX_DEFAULT}"
    CACHE PATH "LLVM install matching the Remill build")
set(MACANDREAS_LLVM_CLANG "${MACANDREAS_LLVM_PREFIX}/bin/clang"
    CACHE FILEPATH "clang used to compile lifted IR")
set(MACANDREAS_REMILL_LIFT "${CMAKE_SOURCE_DIR}/.cache/remill/install/bin/remill-lift-${MACANDREAS_LLVM_MAJOR}"
    CACHE FILEPATH "remill-lift built by tools/recomp/setup-remill.sh")

add_compile_options(-Wall -Wextra -Wpedantic -Werror=return-type)

if(ANDROID)
    # Device-side build (NDK toolchain): only the runtime libraries and the
    # game host. Conversion tools (sa-recomp, sa-verify) and their tests run on
    # the desktop with the linux-dev / dev presets.
    set(MACANDREAS_REMILL_PREFIX "${CMAKE_SOURCE_DIR}/.cache/remill"
        CACHE PATH "Remill build providing the X86 State headers")
    add_subdirectory(runtime/loader)
    add_subdirectory(runtime/manifest)
    add_subdirectory(runtime/settings)
    add_subdirectory(host)
    return()
endif()

find_package(Python3 3.9 REQUIRED COMPONENTS Interpreter)

enable_testing()

add_subdirectory(runtime/loader)
add_subdirectory(runtime/manifest)
add_subdirectory(runtime/settings)
add_subdirectory(tools/pe-inspect)
add_subdirectory(tools/repo-guard)
add_subdirectory(tools/manifest-check)
add_subdirectory(tools/mod-inventory)
add_subdirectory(tools/verify)

find_package(LLVM CONFIG QUIET
    PATHS "${MACANDREAS_LLVM_PREFIX}/lib/cmake/llvm" NO_DEFAULT_PATH)
if(LLVM_FOUND AND NOT LLVM_VERSION_MAJOR EQUAL MACANDREAS_LLVM_MAJOR)
    message(FATAL_ERROR "LLVM at ${MACANDREAS_LLVM_PREFIX} is ${LLVM_PACKAGE_VERSION}, expected major ${MACANDREAS_LLVM_MAJOR}")
endif()
set(MACANDREAS_REMILL_PREFIX "${CMAKE_SOURCE_DIR}/.cache/remill"
    CACHE PATH "Remill checkout built by tools/recomp/setup-remill.sh")

if(LLVM_FOUND)
    message(STATUS "LLVM ${LLVM_PACKAGE_VERSION} found; building recompiler tools")
    add_subdirectory(tools/recomp/state-layout)
    list(APPEND CMAKE_PREFIX_PATH
        "${MACANDREAS_REMILL_PREFIX}/install"
        "${MACANDREAS_REMILL_PREFIX}/dependencies/install"
        "${MACANDREAS_LLVM_PREFIX}")
    find_package(remill CONFIG QUIET)
    if(remill_FOUND)
        message(STATUS "Remill found; building sa-recomp")
        add_subdirectory(runtime/recomp)
        add_subdirectory(tools/recomp/sa-recomp)
    else()
        message(STATUS "Remill not found under ${MACANDREAS_REMILL_PREFIX}; run tools/recomp/setup-remill.sh")
    endif()
else()
    message(STATUS "LLVM ${MACANDREAS_LLVM_MAJOR} not found at ${MACANDREAS_LLVM_PREFIX}; recompiler tools skipped")
endif()
if(APPLE)
    add_subdirectory(host)
    if(TARGET sa-host)
        add_subdirectory(launcher)
    endif()
endif()
add_subdirectory(tests)
