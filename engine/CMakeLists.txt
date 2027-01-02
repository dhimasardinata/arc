cmake_minimum_required(VERSION 3.16)
project(arc_engine CXX)

# Host only: this never touches ESP-IDF.
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()
find_package(Threads REQUIRED)

# Fused multiply-add changes the last bit of results, so it stays off everywhere.
add_library(arc_engine STATIC src/host_rt.cpp)
target_include_directories(arc_engine PUBLIC include)
target_compile_options(arc_engine PUBLIC -ffp-contract=off)

add_library(arc_abi SHARED src/abi.cpp src/host_rt.cpp)
target_include_directories(arc_abi PRIVATE include)
target_compile_options(arc_abi PRIVATE -ffp-contract=off -fvisibility=hidden)
target_link_libraries(arc_abi PRIVATE Threads::Threads)

add_executable(arc-sim src/cli.cpp)
target_link_libraries(arc-sim PRIVATE arc_engine Threads::Threads)

enable_testing()
add_executable(engine_test tests/engine_test.cpp)
target_link_libraries(engine_test PRIVATE arc_engine Threads::Threads)
add_test(NAME engine COMMAND engine_test ${CMAKE_CURRENT_SOURCE_DIR}/..)
add_executable(lab_test tests/lab_test.cpp)
target_link_libraries(lab_test PRIVATE arc_engine)
add_test(NAME lab COMMAND lab_test)
