cmake_minimum_required(VERSION 3.16)
project(outlaw_controller LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

include(FetchContent)

set(GLFW_BUILD_DOCS OFF CACHE BOOL "" FORCE)
set(GLFW_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(GLFW_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)

FetchContent_Declare(
    glfw
    GIT_REPOSITORY https://github.com/glfw/glfw.git
    GIT_TAG 3.4
)

FetchContent_Declare(
    imgui
    GIT_REPOSITORY https://github.com/ocornut/imgui.git
    GIT_TAG v1.91.5
)

FetchContent_MakeAvailable(glfw imgui)

find_package(OpenGL REQUIRED)
find_package(Threads REQUIRED)

add_library(imgui STATIC
    ${imgui_SOURCE_DIR}/imgui.cpp
    ${imgui_SOURCE_DIR}/imgui_draw.cpp
    ${imgui_SOURCE_DIR}/imgui_tables.cpp
    ${imgui_SOURCE_DIR}/imgui_widgets.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_glfw.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_opengl3.cpp
)

target_include_directories(imgui PUBLIC
    ${imgui_SOURCE_DIR}
    ${imgui_SOURCE_DIR}/backends
)

target_link_libraries(imgui PUBLIC glfw OpenGL::GL)

add_executable(outlaw_controller
    main.cpp
    udp_client.hpp
)

target_link_libraries(outlaw_controller PRIVATE
    imgui
    glfw
    OpenGL::GL
    Threads::Threads
)

if(MSVC)
    target_compile_options(outlaw_controller PRIVATE /W4)
else()
    target_compile_options(outlaw_controller PRIVATE -Wall -Wextra)
endif()

if(APPLE)
    target_compile_definitions(imgui PRIVATE GL_SILENCE_DEPRECATION)
    target_compile_definitions(outlaw_controller PRIVATE GL_SILENCE_DEPRECATION)
endif()

if(WIN32)
    target_link_libraries(outlaw_controller PRIVATE ws2_32)
endif()

if(MINGW)
    target_link_options(outlaw_controller PRIVATE
        -static
        -static-libgcc
        -static-libstdc++
    )
endif()
