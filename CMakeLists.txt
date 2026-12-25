cmake_minimum_required(VERSION 3.16)
project(coreprobe VERSION 1.0.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

option(COREPROBE_SANITIZE "Build with address and undefined-behaviour sanitizers" OFF)

add_compile_options(-Wall -Wextra -Wpedantic -Wshadow -Wconversion)
if(COREPROBE_SANITIZE)
  add_compile_options(-fsanitize=address,undefined -fno-omit-frame-pointer)
  add_link_options(-fsanitize=address,undefined)
endif()

find_package(Threads REQUIRED)

add_library(coreprobe_core STATIC
  src/cpu.cpp
  src/cpu_time.cpp
  src/monitor.cpp
  src/report.cpp
  src/target.cpp
  src/telemetry.cpp
)
target_include_directories(coreprobe_core PUBLIC src include)

find_library(RT_LIBRARY rt)  # shm_open lives here before glibc 2.34
if(RT_LIBRARY)
  target_link_libraries(coreprobe_core PUBLIC ${RT_LIBRARY})
endif()

add_executable(coreprobe src/main.cpp src/cli.cpp)
target_link_libraries(coreprobe PRIVATE coreprobe_core)

enable_testing()
add_executable(unit_tests tests/unit_tests.cpp tests/header_c.c)
target_link_libraries(unit_tests PRIVATE coreprobe_core Threads::Threads)
add_test(NAME unit COMMAND unit_tests)

add_executable(misbehave examples/misbehave.cpp)
target_include_directories(misbehave PRIVATE include)
target_link_libraries(misbehave PRIVATE Threads::Threads)
if(COREPROBE_SANITIZE)
  # It crashes on purpose, and the sanitizer would turn that into a normal exit.
  target_compile_options(misbehave PRIVATE -fno-sanitize=all)
  target_link_options(misbehave PRIVATE -fno-sanitize=all)
endif()

add_executable(workload bench/workload.cpp)
target_include_directories(workload PRIVATE include)

add_executable(phases examples/phases.cpp)
target_include_directories(phases PRIVATE include)

find_package(Python3 COMPONENTS Interpreter)
if(Python3_FOUND)
  add_test(NAME integration
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tests/integration.py ${CMAKE_BINARY_DIR})
endif()
