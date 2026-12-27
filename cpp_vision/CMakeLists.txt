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

find_package(Threads REQUIRED)

# nlohmann/json (one header, about 1 MB) for the Server link: downloaded once
set(JSON_DIR "${CMAKE_CURRENT_BINARY_DIR}/json")
if(NOT EXISTS "${JSON_DIR}/nlohmann/json.hpp")
    file(DOWNLOAD
        https://raw.githubusercontent.com/nlohmann/json/v3.11.3/single_include/nlohmann/json.hpp
        "${JSON_DIR}/nlohmann/json.hpp"
        EXPECTED_HASH SHA256=9bea4c8066ef4a1c206b2be5a36302f8926f7fdc6087af5d20b417d0cf103ea6)
endif()

add_executable(kalman_tracker
    main.cpp
    camera.cpp
    yolo_detector.cpp
    kalman_tracker.cpp
    display.cpp
    ../server/vehicle_link.cpp
    ../server/validator.cpp
)

target_include_directories(kalman_tracker PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/../control/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/../server"
    "${JSON_DIR}"
)

if(NOT MSVC)
    target_compile_options(kalman_tracker PRIVATE -Wall -Wextra)
endif()

target_link_libraries(kalman_tracker ${OpenCV_LIBS} ncnn Threads::Threads)