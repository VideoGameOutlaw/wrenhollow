cmake_minimum_required(VERSION 3.20)
project(wrenhollow CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

option(WH_SANITIZE "Build with AddressSanitizer and UndefinedBehaviorSanitizer" OFF)
option(WH_TSAN "Build with ThreadSanitizer" OFF)

add_compile_options(-ffp-contract=off -Wall -Wextra -Wpedantic)
if(WH_SANITIZE)
  add_compile_options(-fsanitize=address,undefined -fno-omit-frame-pointer -fno-sanitize-recover=all)
  add_link_options(-fsanitize=address,undefined)
endif()
if(WH_TSAN)
  add_compile_options(-fsanitize=thread -fno-omit-frame-pointer)
  add_link_options(-fsanitize=thread)
endif()

find_package(Threads REQUIRED)

add_library(wh_core
  src/wh/archetype.cpp src/wh/world.cpp src/wh/commands.cpp src/wh/hierarchy.cpp
  src/wh/jobs.cpp src/wh/schedule.cpp src/wh/serialize.cpp)
target_include_directories(wh_core PUBLIC src)
target_link_libraries(wh_core PUBLIC Threads::Threads)

add_library(wh_sim
  src/gfx/png.cpp src/gfx/raster.cpp
  src/sim/boids.cpp src/sim/physics.cpp src/sim/scene.cpp)
target_link_libraries(wh_sim PUBLIC wh_core)

add_executable(wrenhollow src/app/main.cpp src/app/bench.cpp src/app/record.cpp)
target_link_libraries(wrenhollow PRIVATE wh_sim)

enable_testing()
foreach(t world query commands schedule jobs serialize differential sim png)
  add_executable(test_${t} tests/test_${t}.cpp)
  target_link_libraries(test_${t} PRIVATE wh_sim)
  add_test(NAME ${t} COMMAND test_${t})
endforeach()
