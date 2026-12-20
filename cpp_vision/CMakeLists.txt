cmake_minimum_required(VERSION 3.10)
project(kalman_tracker)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_BUILD_TYPE Release)

# OpenCV
find_package(OpenCV REQUIRED)

# ncnn
find_package(ncnn QUIET)
if(NOT ncnn_FOUND)
    set(ncnn_DIR "$ENV{HOME}/ncnn_kur/lib/cmake/ncnn")
    find_package(ncnn REQUIRED)
endif()

add_executable(kalman_tracker
    main.cpp
    camera.cpp
    yolo_detector.cpp
    kalman_tracker.cpp
    display.cpp
)

target_include_directories(kalman_tracker PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/../control/include"
)

if(NOT MSVC)
    target_compile_options(kalman_tracker PRIVATE -Wall -Wextra)
endif()

target_link_libraries(kalman_tracker ${OpenCV_LIBS} ncnn)