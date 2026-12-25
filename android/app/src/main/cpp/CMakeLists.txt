cmake_minimum_required(VERSION 3.22.1)
project(burnout3_native LANGUAGES C CXX)

get_filename_component(B3_REPO_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../../../../.." ABSOLUTE)
set(B3_BUILD_GEN "${CMAKE_CURRENT_BINARY_DIR}/generated")
file(MAKE_DIRECTORY "${B3_BUILD_GEN}")

execute_process(
    COMMAND "${B3_REPO_ROOT}/tools/release/version_info.sh" "${B3_BUILD_GEN}/version_info.cpp"
    WORKING_DIRECTORY "${B3_REPO_ROOT}"
)

set(SDL3_ROOT "${B3_REPO_ROOT}/ext/SDL3-3.4.2" CACHE PATH "SDL3 source tree")
set(SDL_SHARED ON CACHE BOOL "" FORCE)
set(SDL_STATIC OFF CACHE BOOL "" FORCE)
set(SDL_TEST OFF CACHE BOOL "" FORCE)
set(SDL_TESTS OFF CACHE BOOL "" FORCE)
set(SDL_GPU ON CACHE BOOL "" FORCE)
set(SDL_VULKAN ON CACHE BOOL "" FORCE)
add_subdirectory("${SDL3_ROOT}" "${CMAKE_BINARY_DIR}/sdl3" EXCLUDE_FROM_ALL)

set(B3_CXX_COMMON
    -std=c++20
    -Wall
    -Wextra
    -Werror=return-type
    -ffp-contract=off
    -fno-fast-math
    -fno-strict-aliasing
    -ftrivial-auto-var-init=zero
    -fstrict-flex-arrays=0
    -fno-access-control
    -fpermissive
    -Wno-address-of-temporary
    -DB3_PS2_FLOAT=1
    -DB3_BOUNCE_CANARY=1
    -DB3_HW_DEV=0
    -DB3_NATIVE_FALLBACK=0
    -DB3_ANDROID_STATIC_RENDER=1
    -DB3REPLAY_LIBRARY
    -DSDL_MAIN_HANDLED
)

set(B3_INCLUDES
    "${B3_REPO_ROOT}/include"
    "${B3_REPO_ROOT}/include/gtmath"
    "${B3_REPO_ROOT}/gen/native/include"
    "${B3_REPO_ROOT}/gen/native/table"
    "${B3_REPO_ROOT}/src/native"
    "${B3_REPO_ROOT}/tests"
    "${B3_REPO_ROOT}/tools/native"
    "${B3_REPO_ROOT}/src/b3gfx"
    "${B3_REPO_ROOT}/src/b3replay"
)

file(GLOB B3_GEN_UNITS CONFIGURE_DEPENDS "${B3_REPO_ROOT}/gen/native/units/*.cpp")

file(GLOB B3_REPLAY_CPP "${B3_REPO_ROOT}/src/b3replay/*.cpp")
list(FILTER B3_REPLAY_CPP EXCLUDE REGEX ".*/main\\.cpp$")

set(B3_NATIVE_SRC
    "${B3_REPO_ROOT}/src/b3host/native_backend.cpp"
    "${B3_REPO_ROOT}/src/native/native_table.cpp"
    "${B3_REPO_ROOT}/src/native/hook_table.cpp"
    "${B3_REPO_ROOT}/src/native/input_keys.cpp"
    "${B3_REPO_ROOT}/src/native/input_report.cpp"
    "${B3_REPO_ROOT}/src/native/platform.cpp"
    "${B3_REPO_ROOT}/src/native/platform_crt.cpp"
    "${B3_REPO_ROOT}/src/native/platform_printf.cpp"
    "${B3_REPO_ROOT}/src/native/platform_iop.cpp"
    "${B3_REPO_ROOT}/src/native/platform_kernel.cpp"
    "${B3_REPO_ROOT}/src/native/platform_time.cpp"
    "${B3_REPO_ROOT}/src/native/platform_malloc.cpp"
    "${B3_REPO_ROOT}/src/native/platform_hw.cpp"
    "${B3_REPO_ROOT}/src/native/platform_sif.cpp"
    "${B3_REPO_ROOT}/src/native/platform_disc.cpp"
    "${B3_REPO_ROOT}/src/native/platform_gtfs.cpp"
    "${B3_REPO_ROOT}/src/native/platform_distortion.cpp"
    "${B3_REPO_ROOT}/src/native/platform_devices.cpp"
    "${B3_REPO_ROOT}/src/native/platform_dbc.cpp"
    "${B3_REPO_ROOT}/src/native/platform_charge.cpp"
    "${B3_REPO_ROOT}/src/native/platform_threads.cpp"
    "${B3_REPO_ROOT}/src/native/sampler.cpp"
    "${B3_REPO_ROOT}/src/native/save_card.cpp"
    "${B3_REPO_ROOT}/src/native/save_formats.cpp"
    "${B3_REPO_ROOT}/src/native/save_store.cpp"
    "${B3_REPO_ROOT}/src/native/save_stats.cpp"
    "${B3_REPO_ROOT}/src/native/platform_rwa.cpp"
    "${B3_REPO_ROOT}/src/native/custom_music.cpp"
    "${B3_REPO_ROOT}/src/native/music_decoders.cpp"
    "${B3_REPO_ROOT}/src/native/now_playing.cpp"
    "${B3_REPO_ROOT}/src/native/now_playing_mpris.cpp"
    "${B3_REPO_ROOT}/src/native/now_playing_win.cpp"
    "${B3_REPO_ROOT}/src/audio/rwa_iop.cpp"
    "${B3_REPO_ROOT}/src/audio/b3route.cpp"
    "${B3_REPO_ROOT}/src/audio/spu2_stub_mixer.cpp"
    "${B3_REPO_ROOT}/src/audio/spu2_mixer_impl.cpp"
    "${B3_REPO_ROOT}/src/audio/spu2_split.cpp"
    "${B3_REPO_ROOT}/src/native/platform_movie.cpp"
    "${B3_REPO_ROOT}/src/native/mpeg2_decoder.cpp"
    "${B3_REPO_ROOT}/src/native/platform_vu0.cpp"
    "${B3_REPO_ROOT}/src/native/vu0_unit.cpp"
    "${B3_REPO_ROOT}/src/b3asset/discfs.cpp"
    "${B3_REPO_ROOT}/src/b3mod/mods.cpp"
    "${B3_REPO_ROOT}/src/b3mod/codemod.cpp"
    "${B3_REPO_ROOT}/src/native/code_mods.cpp"
    "${B3_REPO_ROOT}/src/native/script_mods.cpp"
    "${B3_REPO_ROOT}/src/native/script_lua.cpp"
    "${B3_REPO_ROOT}/src/b3settings/settings.cpp"
    "${B3_REPO_ROOT}/src/b3settings/safemode.cpp"
    "${B3_REPO_ROOT}/src/b3settings/page.cpp"
    "${B3_REPO_ROOT}/src/b3settings/menu.cpp"
    "${B3_REPO_ROOT}/src/native/input_bindings.cpp"
    "${B3_REPO_ROOT}/src/b3report/sysinfo.cpp"
    "${B3_REPO_ROOT}/gen/native/vu0/vu0_aot_gen.cpp"
    "${B3_REPO_ROOT}/src/b3host/host.cpp"
    "${B3_REPO_ROOT}/src/b3host/null_backend.cpp"
    "${B3_REPO_ROOT}/src/b3host/hw.cpp"
    "${B3_REPO_ROOT}/src/b3host/vubind.cpp"
    "${B3_REPO_ROOT}/tools/native/native_play.cpp"
    "${B3_REPO_ROOT}/tools/native/gameview_native.cpp"
    "${B3_REPO_ROOT}/src/gameview/scene_capture.cpp"
    "${B3_REPO_ROOT}/src/gameview/hud_capture.cpp"
)

set(B3_GFX_SRC
    "${B3_REPO_ROOT}/src/b3gfx/b3gfx_sdl.cpp"
    "${B3_REPO_ROOT}/src/b3view/scene.cpp"
    "${B3_REPO_ROOT}/src/b3view/carscene.cpp"
    "${B3_REPO_ROOT}/src/b3view/crashscene.cpp"
    "${B3_REPO_ROOT}/src/b3view/sun.cpp"
)

set(B3_REPORT_SRC
    "${B3_REPO_ROOT}/src/b3report/zip.cpp"
    "${B3_REPO_ROOT}/src/b3report/bug_report.cpp"
    "${B3_BUILD_GEN}/version_info.cpp"
)

file(GLOB B3_B3ASSET_RT "${B3_REPO_ROOT}/src/b3asset/*.cpp")
list(FILTER B3_B3ASSET_RT EXCLUDE REGEX ".*/vu1\\.cpp$")
list(FILTER B3_B3ASSET_RT EXCLUDE REGEX ".*/particleshade\\.cpp$")

set(B3_RENDER_EXTRA
    "${B3_REPO_ROOT}/src/b3replay/inproc.cpp"
    "${B3_REPO_ROOT}/src/b3replay/main.cpp"
    "${B3_REPO_ROOT}/src/b3asset/vu1.cpp"
    "${B3_REPO_ROOT}/src/b3asset/particleshade.cpp"
    "${B3_REPO_ROOT}/src/b3asset/chd_libchdr.c"
    "${B3_REPO_ROOT}/android/app/src/main/cpp/android_entry.cpp"
    "${B3_REPO_ROOT}/android/app/src/main/cpp/android_stdio_log.cpp"
    "${B3_REPO_ROOT}/android/app/src/main/cpp/android_cpu.cpp"
    "${B3_REPO_ROOT}/android/app/src/main/cpp/android_vblank_prof.cpp"
    "${B3_REPO_ROOT}/android/app/src/main/cpp/android_hotspot.cpp"
    "${B3_REPO_ROOT}/android/app/src/main/cpp/android_gpu_prof.cpp"
)

set(B3_ANDROID_RELEASE_CXX -O3 -march=armv8.2-a+dotprod -mtune=cortex-a75 -fomit-frame-pointer -fno-plt -fvisibility=hidden -fno-math-errno -ffunction-sections -fdata-sections)
set(B3_ANDROID_RELEASE_C -O3 -march=armv8.2-a+dotprod -mtune=cortex-a75 -fomit-frame-pointer -fno-plt -fvisibility=hidden -fno-math-errno -ffunction-sections -fdata-sections)
option(B3_ANDROID_THINLTO "ThinLTO for libmain (longer link)" ON)
if(B3_ANDROID_THINLTO)
    list(APPEND B3_ANDROID_RELEASE_CXX -flto=thin)
    list(APPEND B3_ANDROID_RELEASE_C -flto=thin)
endif()

set(B3_ALL_CPP
    ${B3_GEN_UNITS}
    ${B3_NATIVE_SRC}
    ${B3_GFX_SRC}
    ${B3_REPLAY_CPP}
    ${B3_REPORT_SRC}
    ${B3_B3ASSET_RT}
    ${B3_RENDER_EXTRA}
)

add_library(main SHARED ${B3_ALL_CPP})

set_source_files_properties(${B3_GEN_UNITS} PROPERTIES COMPILE_OPTIONS "-fno-exceptions;-fno-rtti")

target_compile_options(main PRIVATE
    "$<$<COMPILE_LANGUAGE:CXX>:${B3_CXX_COMMON}>"
    "$<$<COMPILE_LANGUAGE:CXX>:${B3_ANDROID_RELEASE_CXX}>"
    "$<$<COMPILE_LANGUAGE:CXX>:-w>"
    "$<$<COMPILE_LANGUAGE:C>:-std=c17>"
    "$<$<COMPILE_LANGUAGE:C>:${B3_ANDROID_RELEASE_C}>"
    "$<$<COMPILE_LANGUAGE:C>:-w>"
)
target_compile_definitions(main PRIVATE LUA_USE_LINUX LUA_USE_DLOPEN)
set_target_properties(main PROPERTIES CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON)

if(NOT CMAKE_SYSTEM_NAME STREQUAL "Android")
    set_source_files_properties("${B3_REPO_ROOT}/gen/native/vu0/vu0_aot_gen.cpp" PROPERTIES COMPILE_FLAGS "-frounding-math")
endif()
set_source_files_properties("${B3_REPO_ROOT}/src/b3asset/chd_libchdr.c" PROPERTIES LANGUAGE C COMPILE_OPTIONS "-w")

target_include_directories(main PRIVATE ${B3_INCLUDES})

find_library(ANDROID_LOG log)
find_library(ANDROID_Z z)

target_link_libraries(main PRIVATE
    SDL3::SDL3
    ${ANDROID_LOG}
    ${ANDROID_Z}
    atomic
    m
    c++_shared
)

target_link_options(main PRIVATE
    -Wl,--gc-sections
    -Wl,-z,max-page-size=16384
    -fuse-ld=lld
)
if(B3_ANDROID_THINLTO)
    target_link_options(main PRIVATE -flto=thin)
endif()
if(CMAKE_BUILD_TYPE STREQUAL "Release")
    target_link_options(main PRIVATE -Wl,--strip-all)
endif()

add_custom_command(TARGET main POST_BUILD
    COMMAND ${CMAKE_STRIP} --strip-unneeded $<TARGET_FILE:main>
    COMMENT "strip-unneeded libmain.so")