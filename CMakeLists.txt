cmake_minimum_required(VERSION 3.16)

# Host build (tests and tools):   cmake -S . -B build/host && cmake --build build/host
# Vita build:                     cmake -S . -B build/vita -DAMR_VITA=ON  (needs VITASDK)
option(AMR_VITA "Build the PS Vita app with VitaSDK" OFF)

if(AMR_VITA)
  if(NOT DEFINED CMAKE_TOOLCHAIN_FILE)
    if(DEFINED ENV{VITASDK})
      set(CMAKE_TOOLCHAIN_FILE "$ENV{VITASDK}/share/vita.toolchain.cmake" CACHE PATH "toolchain")
    else()
      message(FATAL_ERROR "VITASDK is not set")
    endif()
  endif()
endif()

project(amr_vita C CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(AMR_CORE_SOURCES
  src/core/package.cpp
  src/core/linker.cpp
  src/core/script.cpp
  src/core/props.cpp
  src/core/instance.cpp
  src/core/config.cpp
  src/core/game.cpp
  src/core/vm.cpp
  src/core/natives_core.cpp
  src/core/natives_engine.cpp
  src/core/player.cpp
  src/core/movement.cpp
  src/core/collision.cpp
  src/core/actor_collision.cpp
  src/core/world.cpp
  src/core/kismet.cpp
  src/core/matinee.cpp
  src/core/streaming.cpp
  src/core/scenario.cpp
  src/core/texture.cpp
  src/core/mesh.cpp
  src/core/material.cpp
  src/core/skelmesh.cpp
  src/core/anim.cpp
  src/core/animtree.cpp
  src/core/natives_anim.cpp
  src/core/audio_data.cpp
  src/core/natives_gfx.cpp
)

add_library(amr_core STATIC ${AMR_CORE_SOURCES})
target_include_directories(amr_core PUBLIC src)
if(NOT MSVC)
  target_compile_options(amr_core PRIVATE -Wall -Wextra -Wno-unused-parameter)
  # The collision parsers must drop the same degenerate triangles on the host
  # and the Vita: no fused multiply-add contraction in the geometry math.
  set_source_files_properties(src/core/collision.cpp PROPERTIES COMPILE_OPTIONS "-ffp-contract=off")
endif()

if(AMR_VITA)
  # The Vita app runs the whole core: package reader, linker, instance
  # properties, config, VM, natives and world, plus the M3 GXM scene renderer.
  include("$ENV{VITASDK}/share/vita.cmake" REQUIRED)
  add_executable(amr_vita src/vita/main.cpp src/vita/scene_app.cpp src/vita/render.cpp
    src/vita/scene_file.cpp src/vita/camera.cpp src/vita/alice_file.cpp
    src/vita/game_app.cpp)
  target_link_libraries(amr_vita amr_core
    SceDisplay_stub SceCtrl_stub SceSysmodule_stub SceKernelThreadMgr_stub
    SceAppMgr_stub SceIofilemgr_stub SceSysmem_stub SceLibKernel_stub SceGxm_stub m)
  # ATTRIBUTE2=12 is the community convention for the extended-memory budget
  # (365 MiB instead of 256 MiB); the SDK headers do not document the field.
  # Written to the cache so CMake 3.16 and newer both pass it to mksfoex.
  if(NOT VITA_MKSFOEX_FLAGS MATCHES "ATTRIBUTE2=")
    set(VITA_MKSFOEX_FLAGS "${VITA_MKSFOEX_FLAGS} -d ATTRIBUTE2=12"
        CACHE STRING "vita-mksfoex flags" FORCE)
  endif()
  vita_create_self(eboot.bin amr_vita UNSAFE)
  vita_create_vpk(amr_vita.vpk AMRV00001 eboot.bin VERSION 01.00 NAME "AMR runtime probe"
    FILE ${CMAKE_CURRENT_SOURCE_DIR}/shaders/tex_v.gxp shaders/tex_v.gxp
    FILE ${CMAKE_CURRENT_SOURCE_DIR}/shaders/tex_vc_v.gxp shaders/tex_vc_v.gxp
    FILE ${CMAKE_CURRENT_SOURCE_DIR}/shaders/tex_f.gxp shaders/tex_f.gxp)
else()
  add_executable(amr_inspect src/host/amr_inspect.cpp)
  target_link_libraries(amr_inspect amr_core)
  add_executable(amr_natives src/host/amr_natives.cpp)
  target_link_libraries(amr_natives amr_core)
  add_executable(amr_world src/host/amr_world.cpp)
  target_link_libraries(amr_world amr_core)
  add_executable(amr_instances src/host/amr_instances.cpp)
  target_link_libraries(amr_instances amr_core)
  add_executable(amr_run src/host/amr_run.cpp)
  target_link_libraries(amr_run amr_core)
  add_executable(amr_config src/host/amr_config.cpp)
  target_link_libraries(amr_config amr_core)
  add_executable(amr_collision src/host/amr_collision.cpp)
  target_link_libraries(amr_collision amr_core)
  add_executable(amr_textures src/host/amr_textures.cpp)
  target_link_libraries(amr_textures amr_core)
  add_executable(amr_meshes src/host/amr_meshes.cpp)
  target_link_libraries(amr_meshes amr_core)
  add_executable(amr_skel src/host/amr_skel.cpp)
  target_link_libraries(amr_skel amr_core)
  add_executable(amr_audio src/host/amr_audio.cpp)
  target_link_libraries(amr_audio amr_core)
  add_executable(amr_ui src/host/amr_ui.cpp)
  target_link_libraries(amr_ui amr_core)
  add_executable(amr_alice_assets src/vita/alice_assets.cpp src/vita/alice_file.cpp)
  target_link_libraries(amr_alice_assets amr_core)
  add_executable(amr_game_probe src/vita/game_camera_probe.cpp src/vita/camera.cpp)
  target_link_libraries(amr_game_probe amr_core)

  enable_testing()
  add_executable(amr_unit_tests tests/unit/test_main.cpp tests/unit/test_package.cpp
    tests/unit/test_props.cpp tests/unit/test_vm.cpp tests/unit/test_natives_core.cpp
    tests/unit/test_world_data.cpp tests/unit/test_config.cpp tests/unit/test_game.cpp
    tests/unit/test_player.cpp tests/unit/test_kismet.cpp tests/unit/test_scenario.cpp
    tests/unit/test_streaming.cpp
    tests/unit/test_matinee.cpp
    tests/unit/test_texture.cpp tests/unit/test_collision.cpp tests/unit/test_mesh.cpp
    tests/unit/test_anim.cpp tests/unit/test_animtree.cpp tests/unit/test_actor_collision.cpp
    tests/unit/test_audio.cpp
    tests/unit/test_gfx.cpp)
  target_link_libraries(amr_unit_tests amr_core)
  add_test(NAME unit COMMAND amr_unit_tests)
endif()
