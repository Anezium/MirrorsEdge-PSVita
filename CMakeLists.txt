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
  src/core/vm.cpp
  src/core/natives_core.cpp
  src/core/natives_engine.cpp
  src/core/world.cpp
)

add_library(amr_core STATIC ${AMR_CORE_SOURCES})
target_include_directories(amr_core PUBLIC src)
if(NOT MSVC)
  target_compile_options(amr_core PRIVATE -Wall -Wextra -Wno-unused-parameter)
endif()

if(AMR_VITA)
  # M0 only needs the package reader, the linker and the bytecode transcoder.
  # The other core files are still being written, and vm.cpp does not compile
  # with arm-vita-eabi-g++ yet, so the subset gets its own library and amr_core
  # stays out of the default Vita build (nothing here links it).
  add_library(amr_core_vita STATIC
    src/core/package.cpp
    src/core/linker.cpp
    src/core/script.cpp
  )
  target_include_directories(amr_core_vita PUBLIC src)
  target_compile_options(amr_core_vita PRIVATE -Wall -Wextra -Wno-unused-parameter)
  set_target_properties(amr_core PROPERTIES EXCLUDE_FROM_ALL TRUE)

  include("$ENV{VITASDK}/share/vita.cmake" REQUIRED)
  add_executable(amr_vita src/vita/main.cpp)
  target_link_libraries(amr_vita amr_core_vita
    SceDisplay_stub SceCtrl_stub SceSysmodule_stub SceKernelThreadMgr_stub
    SceAppMgr_stub SceIofilemgr_stub SceSysmem_stub SceLibKernel_stub m)
  # ATTRIBUTE2=12 is the community convention for the extended-memory budget
  # (365 MiB instead of 256 MiB); the SDK headers do not document the field.
  # Written to the cache so CMake 3.16 and newer both pass it to mksfoex.
  if(NOT VITA_MKSFOEX_FLAGS MATCHES "ATTRIBUTE2=")
    set(VITA_MKSFOEX_FLAGS "${VITA_MKSFOEX_FLAGS} -d ATTRIBUTE2=12"
        CACHE STRING "vita-mksfoex flags" FORCE)
  endif()
  vita_create_self(eboot.bin amr_vita UNSAFE)
  vita_create_vpk(amr_vita.vpk AMRV00001 eboot.bin VERSION 01.00 NAME "AMR runtime probe")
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

  enable_testing()
  add_executable(amr_unit_tests tests/unit/test_main.cpp tests/unit/test_package.cpp
    tests/unit/test_props.cpp tests/unit/test_vm.cpp tests/unit/test_natives_core.cpp
    tests/unit/test_world_data.cpp tests/unit/test_config.cpp)
  target_link_libraries(amr_unit_tests amr_core)
  add_test(NAME unit COMMAND amr_unit_tests)
endif()
