cmake_minimum_required(VERSION 3.20)
project(sheriff_gcs_cpp VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(OpenGL REQUIRED)

include(FetchContent)

# 1. GLFW (Window and OpenGL context management)
FetchContent_Declare(
  glfw
  GIT_REPOSITORY https://github.com/glfw/glfw.git
  GIT_TAG 3.4
  GIT_SHALLOW TRUE
)
set(GLFW_BUILD_DOCS OFF CACHE BOOL "" FORCE)
set(GLFW_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(GLFW_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(glfw)

# 2. Dear ImGui (Docking + Multi-Viewport support)
FetchContent_Declare(
  imgui
  GIT_REPOSITORY https://github.com/ocornut/imgui.git
  GIT_TAG docking
  GIT_SHALLOW TRUE
)
FetchContent_MakeAvailable(imgui)

# 3. ImPlot (Real-time telemetry plots)
FetchContent_Declare(
  implot
  GIT_REPOSITORY https://github.com/epezent/implot.git
  GIT_TAG master
  GIT_SHALLOW TRUE
)
FetchContent_MakeAvailable(implot)

# 4. nlohmann/json (Telemetry and command serialization)
FetchContent_Declare(
  nlohmann_json
  GIT_REPOSITORY https://github.com/nlohmann/json.git
  GIT_TAG v3.11.3
  GIT_SHALLOW TRUE
)
set(JSON_BuildTests OFF CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(nlohmann_json)

# 5. IXWebSocket (Live WebSocket telemetry client)
FetchContent_Declare(
  ixwebsocket
  GIT_REPOSITORY https://github.com/machinezone/IXWebSocket.git
  GIT_TAG v11.4.5
  GIT_SHALLOW TRUE
)
set(USE_TLS OFF CACHE BOOL "" FORCE)
set(USE_ZLIB OFF CACHE BOOL "" FORCE)
set(USE_OPEN_SSL OFF CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(ixwebsocket)

# 6. GLM (3D linear algebra and transformations)
FetchContent_Declare(
  glm
  GIT_REPOSITORY https://github.com/g-truc/glm.git
  GIT_TAG 1.0.1
  GIT_SHALLOW TRUE
)
set(GLM_BUILD_TESTS OFF CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(glm)

# 7. tinygltf (Blender .glb / .gltf asset loader)
FetchContent_Declare(
  tinygltf
  GIT_REPOSITORY https://github.com/syoyo/tinygltf.git
  GIT_TAG v2.9.3
  GIT_SHALLOW TRUE
)
set(TINYGLTF_BUILD_LOADER_EXAMPLE OFF CACHE BOOL "" FORCE)
set(TINYGLTF_HEADER_ONLY ON CACHE BOOL "" FORCE)
set(TINYGLTF_INSTALL OFF CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(tinygltf)

add_library(imgui_implot STATIC
  ${imgui_SOURCE_DIR}/imgui.cpp
  ${imgui_SOURCE_DIR}/imgui_demo.cpp
  ${imgui_SOURCE_DIR}/imgui_draw.cpp
  ${imgui_SOURCE_DIR}/imgui_tables.cpp
  ${imgui_SOURCE_DIR}/imgui_widgets.cpp
  ${imgui_SOURCE_DIR}/backends/imgui_impl_glfw.cpp
  ${imgui_SOURCE_DIR}/backends/imgui_impl_opengl3.cpp
  ${implot_SOURCE_DIR}/implot.cpp
  ${implot_SOURCE_DIR}/implot_items.cpp
)

target_include_directories(imgui_implot PUBLIC
  ${imgui_SOURCE_DIR}
  ${imgui_SOURCE_DIR}/backends
  ${implot_SOURCE_DIR}
)

target_compile_definitions(imgui_implot PUBLIC GLFW_INCLUDE_NONE)
target_link_libraries(imgui_implot PUBLIC glfw OpenGL::GL)

add_executable(sheriff_gcs
  src/main.cpp
  src/core/TelemetryStore.cpp
  src/net/SimTelemetryGenerator.cpp
  src/net/WsTelemetryClient.cpp
  src/render3d/GlFunctions.cpp
  src/render3d/GltfModel.cpp
  src/render3d/DigitalTwinRenderer.cpp
  src/ui/Theme.cpp
  src/ui/TelemetryChartsPanel.cpp
  src/ui/ControlConsolePanel.cpp
  src/ui/EventTimelinePanel.cpp
  src/ui/DashboardLayout.cpp
)

target_include_directories(sheriff_gcs PRIVATE
  src
  ${tinygltf_SOURCE_DIR}
)

target_link_libraries(sheriff_gcs PRIVATE
  imgui_implot
  nlohmann_json::nlohmann_json
  ixwebsocket
  glm::glm
)

if(WIN32)
  target_compile_definitions(sheriff_gcs PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
endif()

if(MSVC)
  target_compile_options(sheriff_gcs PRIVATE /W4 /utf-8)
else()
  target_compile_options(sheriff_gcs PRIVATE -Wall -Wextra -Wpedantic)
endif()

# Copy .glb 3D assets next to the executable if present in ../visualization/public/models
set(SHERIFF_MODELS_SRC "${CMAKE_CURRENT_SOURCE_DIR}/../visualization/public/models")
if(EXISTS "${SHERIFF_MODELS_SRC}")
  add_custom_command(TARGET sheriff_gcs POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:sheriff_gcs>/models"
    COMMAND ${CMAKE_COMMAND} -E copy_directory "${SHERIFF_MODELS_SRC}" "$<TARGET_FILE_DIR:sheriff_gcs>/models"
  )
endif()