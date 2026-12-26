cmake_minimum_required(VERSION 3.16)
project(sheriff_control LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_library(sheriff_control INTERFACE)
target_include_directories(sheriff_control INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/include)

add_executable(control_unit_tests tests/test_control_units.cpp)
target_link_libraries(control_unit_tests PRIVATE sheriff_control)
if(MSVC)
    target_compile_options(control_unit_tests PRIVATE /W4)
else()
    target_compile_options(control_unit_tests PRIVATE -Wall -Wextra)
endif()
