cmake_policy(SET CMP0157 NEW)
enable_language(Swift)
set_property(DIRECTORY PROPERTY COMPILE_OPTIONS "")

include(FetchContent)
FetchContent_Declare(sparkle
    URL https://github.com/sparkle-project/Sparkle/releases/download/2.10.1/Sparkle-2.10.1.tar.xz
    URL_HASH SHA256=1a856d2a9edb8e628de88121d7be04cf0e2167f8641650b78fca00b14244cf27
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    SOURCE_SUBDIR no-cmake)
FetchContent_MakeAvailable(sparkle)
set(MACANDREAS_SPARKLE_DIR "${sparkle_SOURCE_DIR}" CACHE INTERNAL "Sparkle's framework and tools (bin/)")

set(MACANDREAS_VERSION "${PROJECT_VERSION}" CACHE STRING "MacAndreas version, X.Y.Z with an optional -suffix")
if(NOT MACANDREAS_VERSION MATCHES "^([0-9]+)\\.([0-9]+)\\.([0-9]+)")
    message(FATAL_ERROR "MACANDREAS_VERSION must start with X.Y.Z, got '${MACANDREAS_VERSION}'")
endif()
set(MACANDREAS_SHORT_VERSION "${CMAKE_MATCH_1}.${CMAKE_MATCH_2}.${CMAKE_MATCH_3}")
math(EXPR MACANDREAS_BUILD_NUMBER "${CMAKE_MATCH_1} * 10000 + ${CMAKE_MATCH_2} * 100 + ${CMAKE_MATCH_3}")
execute_process(COMMAND git rev-parse --short HEAD WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
    OUTPUT_VARIABLE MACANDREAS_COMMIT OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
set(MACANDREAS_FEED_URL "https://github.com/chocoguy/MacAndreas/releases/latest/download/appcast.xml"
    CACHE STRING "Sparkle appcast URL")
file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/sparkle-public-key.txt" MACANDREAS_SPARKLE_PUBLIC_KEY LIMIT_COUNT 1)
set(MACANDREAS_SIGN_IDENTITY "-" CACHE STRING "Code signing identity for local bundles; tools/release.sh re-signs releases")
find_program(MACANDREAS_LLD ld64.lld
    HINTS "/opt/homebrew/opt/lld@${MACANDREAS_LLVM_MAJOR}/bin" "${MACANDREAS_LLVM_PREFIX}/bin"
    NO_DEFAULT_PATH)
set(MACANDREAS_REMILL_SEMANTICS
    "${MACANDREAS_REMILL_PREFIX}/install/share/remill/${MACANDREAS_LLVM_MAJOR}/semantics/x86.bc")

add_executable(MacAndreas MACOSX_BUNDLE
    Sources/LauncherApp.swift
    Sources/ContentView.swift
    Sources/Model.swift
    Sources/Config.swift
    Sources/Paths.swift
    Sources/Tools.swift
    Sources/Stamp.swift
    Sources/Displays.swift
    Sources/Headless.swift
    Sources/ModSettings.swift
    Sources/Diagnostics.swift
    Sources/Storage.swift
    Sources/StorageView.swift
    Sources/LogsView.swift
    Sources/UpdateStatus.swift
    Sources/UpdatesView.swift
    Sources/Updater.swift
)
set_target_properties(MacAndreas PROPERTIES
    MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/Info.plist.in"
    MACOSX_BUNDLE_BUNDLE_NAME "MacAndreas"
    MACOSX_BUNDLE_GUI_IDENTIFIER "org.macandreas.launcher"
    MACOSX_BUNDLE_BUNDLE_VERSION "${MACANDREAS_BUILD_NUMBER}"
    MACOSX_BUNDLE_SHORT_VERSION_STRING "${MACANDREAS_SHORT_VERSION}"
    Swift_LANGUAGE_VERSION 5
    Swift_COMPILATION_MODE wholemodule)
target_compile_options(MacAndreas PRIVATE $<$<COMPILE_LANGUAGE:Swift>:-parse-as-library -F${sparkle_SOURCE_DIR}>)
target_link_options(MacAndreas PRIVATE "-F${sparkle_SOURCE_DIR}" "SHELL:-Xlinker -rpath -Xlinker @executable_path/../Frameworks")
target_link_libraries(MacAndreas PRIVATE "-framework SwiftUI" "-framework AppKit" "-framework CryptoKit"
    "-framework Sparkle")

set(MA_BUNDLE_ARGS
    -DBUNDLE=$<TARGET_BUNDLE_DIR:MacAndreas>
    -DSA_HOST=$<TARGET_FILE:sa-host>
    -DSA_VERIFY=$<TARGET_FILE:sa-verify>
    -DMANIFEST_DIR=${CMAKE_SOURCE_DIR}/manifest
    -DMOD_SETTINGS_SCHEMA=${CMAKE_SOURCE_DIR}/mods/settings.yaml
    -DICON=${CMAKE_CURRENT_SOURCE_DIR}/AppIcon.png
    -DANALYSIS_DIR=${CMAKE_SOURCE_DIR}/analysis/sa-1.0us
    -DSPARKLE_FRAMEWORK=${sparkle_SOURCE_DIR}/Sparkle.framework
    -DSPARKLE_LICENSE=${sparkle_SOURCE_DIR}/LICENSE
    -DHOST_ENTITLEMENTS=${CMAKE_CURRENT_SOURCE_DIR}/sa-host.entitlements
    -DSIGN_IDENTITY=${MACANDREAS_SIGN_IDENTITY}
    -DNOTICES=${CMAKE_SOURCE_DIR}/THIRD_PARTY_NOTICES.md
    -DLICENSE_FILE=${CMAKE_SOURCE_DIR}/LICENSE)
set(MA_BUNDLE_DEPENDS MacAndreas sa-host sa-verify)
if(TARGET sa-recomp)
    list(APPEND MA_BUNDLE_DEPENDS sa-recomp ma_guest_intrinsics)
    list(APPEND MA_BUNDLE_ARGS
        -DSA_RECOMP=$<TARGET_FILE:sa-recomp>
        -DINTRINSICS=${MA_GUEST_INTRINSICS_BC}
        -DLLD=${MACANDREAS_LLD}
        -DSEMANTICS=${MACANDREAS_REMILL_SEMANTICS})
endif()
add_custom_target(MacAndreas-bundle ALL
    COMMAND ${CMAKE_COMMAND} ${MA_BUNDLE_ARGS} -P ${CMAKE_CURRENT_SOURCE_DIR}/bundle.cmake
    COMMENT "Assembling MacAndreas.app"
    VERBATIM)
add_dependencies(MacAndreas-bundle ${MA_BUNDLE_DEPENDS})
