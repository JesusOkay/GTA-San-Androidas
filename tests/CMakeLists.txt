add_executable(test_pe_synthetic loader/test_pe_synthetic.cpp)
target_include_directories(test_pe_synthetic PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(test_pe_synthetic PRIVATE MacAndreas::loader)
add_test(NAME loader.pe_synthetic COMMAND test_pe_synthetic)

add_executable(test_manifest manifest/test_manifest.cpp)
target_include_directories(test_manifest PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(test_manifest PRIVATE MacAndreas::manifest)
add_test(NAME manifest.parse_and_check COMMAND test_manifest)

add_executable(test_settings settings/test_settings.cpp)
target_include_directories(test_settings PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(test_settings PRIVATE MacAndreas::settings)
add_test(NAME settings.schema_and_values COMMAND test_settings)

add_test(NAME manifest.check_repo
    COMMAND manifest-check --schema ${CMAKE_SOURCE_DIR}/mods/settings.yaml ${CMAKE_SOURCE_DIR}/manifest)
add_test(NAME manifest.check_rejects_seeded_overlap
    COMMAND manifest-check ${CMAKE_SOURCE_DIR}/manifest ${CMAKE_CURRENT_SOURCE_DIR}/manifest/seeded)
set_tests_properties(manifest.check_rejects_seeded_overlap PROPERTIES WILL_FAIL TRUE)
add_test(NAME manifest.seeded_overlap_reported
    COMMAND manifest-check ${CMAKE_CURRENT_SOURCE_DIR}/manifest/seeded)
set_tests_properties(manifest.seeded_overlap_reported PROPERTIES
    PASS_REGULAR_EXPRESSION "nop at 0x0053e924 \\(widescreen/seeded-overlap\\) overlaps byte_patch at 0x0053e923")

add_executable(test_game_exe loader/test_game_exe.cpp)
target_include_directories(test_game_exe PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(test_game_exe PRIVATE MacAndreas::loader)
add_test(NAME game.exe_identity COMMAND test_game_exe "${MACANDREAS_GAME_DIR}")
set_tests_properties(game.exe_identity PROPERTIES SKIP_RETURN_CODE 77 LABELS game)

add_executable(test_recomp_target recomp/test_target.cpp)
target_include_directories(test_recomp_target PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_SOURCE_DIR}/tools/recomp/sa-recomp)
add_test(NAME recomp.target_selection COMMAND test_recomp_target)
add_test(NAME recomp.android_fixture_generate
    COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_SOURCE_DIR}/tools/recomp/make_android_fixture.py
        --out ${CMAKE_CURRENT_BINARY_DIR}/android_fixture)
add_test(NAME recomp.android_fixture_check
    COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_SOURCE_DIR}/tools/recomp/check_android_fixture.py
        --fixture ${CMAKE_CURRENT_BINARY_DIR}/android_fixture --repo ${CMAKE_SOURCE_DIR})
set_tests_properties(recomp.android_fixture_check PROPERTIES DEPENDS recomp.android_fixture_generate)

add_executable(test_android_assumptions
    ${CMAKE_SOURCE_DIR}/runtime/android/src/guest_mem_portable.cpp
    ${CMAKE_SOURCE_DIR}/runtime/android/src/ma_android_probe.cpp
    ${CMAKE_SOURCE_DIR}/runtime/android/tests/test_android_assumptions.cpp)
target_include_directories(test_android_assumptions PRIVATE ${CMAKE_SOURCE_DIR}/runtime/android/include)
target_link_libraries(test_android_assumptions PRIVATE ${CMAKE_DL_LIBS})
add_test(NAME android.assumptions_host4k COMMAND test_android_assumptions --check-host-assumptions)
set_tests_properties(android.assumptions_host4k PROPERTIES SKIP_RETURN_CODE 77)
add_test(NAME android.assumptions_android16k COMMAND test_android_assumptions --check-android-16k)
add_test(NAME android.guestmem_roundtrip COMMAND test_android_assumptions --guestmem)
add_test(NAME android.probe_pending_paths COMMAND test_android_assumptions --probe-pending)

add_executable(lift_smoke_host recomp/lift_smoke_host.cpp)
target_include_directories(lift_smoke_host PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(lift_smoke_host PRIVATE MacAndreas::loader)
set_target_properties(lift_smoke_host PROPERTIES ENABLE_EXPORTS ON)

if(TARGET state-layout-check)
    add_test(NAME game.lift_smoke
        COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_CURRENT_SOURCE_DIR}/recomp/lift_smoke.py
            --remill-lift "${MACANDREAS_REMILL_LIFT}"
            --clang "${MACANDREAS_LLVM_CLANG}"
            --host $<TARGET_FILE:lift_smoke_host>
            --layout-check $<TARGET_FILE:state-layout-check>
            --game-dir "${MACANDREAS_GAME_DIR}"
            --work "${CMAKE_CURRENT_BINARY_DIR}/lift_smoke")
    set_tests_properties(game.lift_smoke PROPERTIES SKIP_RETURN_CODE 77 LABELS "game;recomp")
endif()

if(TARGET sa_recomp_ir)
    add_executable(test_mid_hook recomp/test_mid_hook.cpp)
    target_include_directories(test_mid_hook PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(test_mid_hook PRIVATE sa_recomp_ir)
    target_compile_options(test_mid_hook PRIVATE -Wno-unused-parameter -Wno-pedantic)
    add_test(NAME recomp.mid_hook_wrapper COMMAND test_mid_hook)
endif()

add_test(NAME game.sa_verify_accepts COMMAND sa-verify "${MACANDREAS_GAME_DIR}/gta_sa.exe")
set_tests_properties(game.sa_verify_accepts PROPERTIES LABELS game)
if(NOT EXISTS "${MACANDREAS_GAME_DIR}/gta_sa.exe")
    set_tests_properties(game.sa_verify_accepts PROPERTIES DISABLED TRUE)
endif()

if(TARGET sa-host-core)
    add_executable(test_host_runtime host/test_host_runtime.cpp)
    target_include_directories(test_host_runtime PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(test_host_runtime PRIVATE sa-host-core)
    add_test(NAME host.runtime COMMAND test_host_runtime)

    add_executable(test_audio_exit audio/test_audio_exit.cpp)
    target_link_libraries(test_audio_exit PRIVATE sa-host-core)
    add_test(NAME host.audio_exit COMMAND test_audio_exit "${CMAKE_CURRENT_BINARY_DIR}/audio_exit.wav")

    add_executable(test_gfx gfx/test_gfx.cpp)
    target_include_directories(test_gfx PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(test_gfx PRIVATE sa-host-core)
    add_test(NAME host.gfx COMMAND test_gfx)
endif()

# Touch -> pad mapping reference (host/src/input/touch_map.hpp, mirrored by the
# Java overlay): pure logic only, no guest memory, no GL.
add_executable(test_touch_map input/test_touch_map.cpp)
target_include_directories(test_touch_map PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_SOURCE_DIR}/host/src)
add_test(NAME input.touch_map COMMAND test_touch_map)

# Bench program parser / predicate / section-math tests: pure logic only
# (bench_parse.cpp + input keys), builds on Linux without sa-host-core.
add_executable(test_bench host/test_bench.cpp
    ${CMAKE_SOURCE_DIR}/host/src/bench/bench_parse.cpp
    ${CMAKE_SOURCE_DIR}/host/src/input/keys.cpp
    ${CMAKE_SOURCE_DIR}/host/src/input/input_state.cpp)
target_include_directories(test_bench PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_SOURCE_DIR}/host/src)
add_test(NAME host.bench COMMAND test_bench)

# Shader generators on any desktop: MSL byte-identity dumps and GLSL ES
# validation with glslangValidator (tests/gfx/test_shadergen.cpp).
add_library(ma_shadergen STATIC
    ${CMAKE_SOURCE_DIR}/host/src/gfx/ff.cpp
    ${CMAKE_SOURCE_DIR}/host/src/gfx/sm.cpp
    ${CMAKE_SOURCE_DIR}/host/src/gfx/sm_msl.cpp)
target_include_directories(ma_shadergen PUBLIC ${CMAKE_SOURCE_DIR}/host/src)
target_compile_options(ma_shadergen PRIVATE -Wno-unused-parameter)
add_executable(test_shadergen gfx/test_shadergen.cpp)
target_link_libraries(test_shadergen PRIVATE ma_shadergen)
add_test(NAME gfx.glsl_validates COMMAND test_shadergen --check-glsl)
set_tests_properties(gfx.glsl_validates PROPERTIES SKIP_RETURN_CODE 77)
add_test(NAME gfx.pow_guard COMMAND test_shadergen --check-pow-guard)


add_executable(test_bc_decode gfx/test_bc_decode.cpp ${CMAKE_SOURCE_DIR}/host/src/gfx/bc_decode.cpp)
target_include_directories(test_bc_decode PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_SOURCE_DIR}/host/src)
add_test(NAME gfx.bc_decode COMMAND test_bc_decode)

add_executable(test_graphics_options host/test_graphics_options.cpp
    ${CMAKE_SOURCE_DIR}/host/src/native/graphics.cpp)
target_include_directories(test_graphics_options PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_SOURCE_DIR}/host/src)
target_compile_definitions(test_graphics_options PRIVATE GRAPHICS_LOGIC_ONLY)
add_test(NAME host.graphics_options COMMAND test_graphics_options)

# RUMBLE: controller vibration mapping (freq -> amplitude, duration clamp,
# packed event, AND gate, pad selection): pure logic only, no guest memory.
add_executable(test_rumble host/test_rumble.cpp ${CMAKE_SOURCE_DIR}/host/src/input/rumble.cpp)
target_include_directories(test_rumble PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_SOURCE_DIR}/host/src)
target_compile_definitions(test_rumble PRIVATE RUMBLE_LOGIC_ONLY)
add_test(NAME host.rumble COMMAND test_rumble)

# High-fps clamp state machine + ported math: pure logic only, no guest memory.
add_executable(test_highfps host/test_highfps.cpp ${CMAKE_SOURCE_DIR}/host/src/native/highfps.cpp)
target_include_directories(test_highfps PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_definitions(test_highfps PRIVATE HIGHFPS_LOGIC_ONLY)
add_test(NAME highfps.clamp_and_math COMMAND test_highfps)

# RES: resolution ladder + mode list + present-fit math: pure logic only
# (settings.cpp + present_fit.cpp), no guest memory.
add_executable(test_res host/test_res.cpp
    ${CMAKE_SOURCE_DIR}/host/src/settings.cpp
    ${CMAKE_SOURCE_DIR}/host/src/platform/present_fit.cpp)
target_include_directories(test_res PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_SOURCE_DIR}/host/src)
add_test(NAME res.modes_and_fit COMMAND test_res)

# Native menu frontend: screen-table builder + settings save/generation +
# VULKAN DRIVERS page (temporary vkdrivers dir). Pure logic only
# (MENU_FRONTEND_LOGIC_ONLY + settings lib), no guest memory.
add_executable(test_menu_frontend host/test_menu_frontend.cpp
    ${CMAKE_SOURCE_DIR}/host/src/native/menu_frontend.cpp
    ${CMAKE_SOURCE_DIR}/host/src/gfx/vk/driver_manager.cpp)
target_include_directories(test_menu_frontend PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_SOURCE_DIR}/host/src)
target_compile_definitions(test_menu_frontend PRIVATE MENU_FRONTEND_LOGIC_ONLY
    MA_MANIFEST_DIR="${CMAKE_SOURCE_DIR}/manifest")
target_link_libraries(test_menu_frontend PRIVATE MacAndreas::settings)
add_test(NAME menu.frontend COMMAND test_menu_frontend)

# Runtime glitch classifier: pure C++, no GL/EGL, validated headless on Linux.
add_executable(test_glitch_probe gfx/test_glitch_probe.cpp)
target_include_directories(test_glitch_probe PRIVATE ${CMAKE_SOURCE_DIR}/host/src)
add_test(NAME gfx.glitch_probe COMMAND test_glitch_probe)

# Spatial-upscaling host logic (post.hpp phase detector, scaling math, preset
# tables) + glslangValidator on every upscale shader. Pure C++, no GL.
add_executable(test_upscale gfx/test_upscale.cpp ${CMAKE_SOURCE_DIR}/host/src/gfx/post.cpp)
target_include_directories(test_upscale PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_SOURCE_DIR}/host/src)
add_test(NAME gfx.upscale COMMAND test_upscale)

# I-PERF (docs/audit4/21): dev_clear menu-gate predicate, schema lock for the
# read_config overlay keys + graphics.preset=custom default, and the highfps
# input table the [SP] clamp message reports. Pure C++, no GL, no guest.
add_executable(test_upscale_config gfx/test_upscale_config.cpp
    ${CMAKE_SOURCE_DIR}/host/src/gfx/post.cpp
    ${CMAKE_SOURCE_DIR}/host/src/native/highfps.cpp)
target_include_directories(test_upscale_config PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_SOURCE_DIR}/host/src)
target_compile_definitions(test_upscale_config PRIVATE HIGHFPS_LOGIC_ONLY)
target_link_libraries(test_upscale_config PRIVATE MacAndreas::settings)
add_test(NAME gfx.upscale_config COMMAND test_upscale_config)

# docs/modern: new library tests
include(${CMAKE_SOURCE_DIR}/tests/gfx/retire.cmake)
include(${CMAKE_SOURCE_DIR}/tests/gfx/cmd_queue.cmake)
include(${CMAKE_SOURCE_DIR}/tests/gfx/render_thread.cmake)
include(${CMAKE_SOURCE_DIR}/tests/gfx/vk_tables.cmake)
include(${CMAKE_SOURCE_DIR}/tests/platform/energy_tests.cmake)
if(NOT TARGET ma_jobs)
    include(${CMAKE_SOURCE_DIR}/host/src/jobs/jobs.cmake)
endif()
include(${CMAKE_SOURCE_DIR}/tests/jobs/jobs_tests.cmake)
# Vulkan-dependent tests need the loader, the headers and shaderc. Hosts
# without them (stock macOS runners) still build and run everything else.
find_library(MA_TESTS_VULKAN_LIB NAMES vulkan)
find_path(MA_TESTS_VULKAN_INCLUDE vulkan/vulkan.h)
find_path(MA_TESTS_SHADERC_INCLUDE shaderc/shaderc.hpp)
find_library(MA_TESTS_SHADERC_LIB NAMES shaderc_shared shaderc shaderc_combined)
if(MA_TESTS_VULKAN_LIB AND MA_TESTS_VULKAN_INCLUDE AND MA_TESTS_SHADERC_INCLUDE AND MA_TESTS_SHADERC_LIB)
if(NOT TARGET ma_caps)
    include(${CMAKE_SOURCE_DIR}/host/src/caps/caps.cmake)
endif()
add_executable(test_caps caps/caps_test.cpp)
target_link_libraries(test_caps PRIVATE ma_caps)
target_include_directories(test_caps PRIVATE ${CMAKE_SOURCE_DIR}/tests)
target_compile_definitions(test_caps PRIVATE MACANDREAS_VKPROBE_TXT="${CMAKE_SOURCE_DIR}/docs/modern/vkprobe-v2244.txt")
add_test(NAME caps.gates COMMAND test_caps)
include(${CMAKE_SOURCE_DIR}/tests/gfx/vk_driver.cmake)
include(${CMAKE_SOURCE_DIR}/tests/gfx/vk_menu.cmake)
include(${CMAKE_SOURCE_DIR}/tests/gfx/vk_ring.cmake)
include(${CMAKE_SOURCE_DIR}/tests/gfx/vk_tex.cmake)
include(${CMAKE_SOURCE_DIR}/tests/gfx/vk_upscale.cmake)
include(${CMAKE_SOURCE_DIR}/tests/gfx/vk_sgsr2.cmake)
include(${CMAKE_SOURCE_DIR}/tests/gfx/vk_armasr.cmake)
else()
    message(STATUS "Vulkan loader/headers or shaderc not found: caps and gfx.vk_* tests skipped")
endif()
include(${CMAKE_SOURCE_DIR}/tests/gfx/temporal.cmake)
