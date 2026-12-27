# Server module (C++). The tests in tests/ are Python and run these programs.
#
# Build (from the server folder):
#   cmake -S . -B build
#   cmake --build build
#
# Programs:
#   sheriff_server        the ground-station server (Crow)
#   mock_sheriff          fake vehicle for tests and demos
#   sheriff_vehicle       VehicleLink with a simulated onboard side (Linux / Raspberry Pi only)
#   sheriff_console       interactive demo: fake vehicle + fake UI, you type the operator commands
#   sheriff_demo          the six SRV scenarios as a demo, results as CSV files
#   sheriff_cli           storage / history / validator as a JSON-lines tool (used by the Python tests)
#   validator_cli         the validator as a line tool (used by tests/test_validator.py)
#
# Libraries: nlohmann/json, IXWebSocket, Crow and Asio are downloaded on the first build (json and
# IXWebSocket are the same versions as visualization_cpp). SQLite is taken from the system if it is
# installed, otherwise downloaded.
# Offline build: -DSHERIFF_DEPS_DIR=<folder with json/include/nlohmann/json.hpp, IXWebSocket/,
#                crow/include/crow.h and asio/asio/include/asio.hpp>
cmake_minimum_required(VERSION 3.20)
project(sheriff_server CXX C)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release)
endif()

find_package(Threads REQUIRED)
include(FetchContent)

set(SHERIFF_DEPS_DIR "" CACHE PATH "Folder with local copies of the libraries (offline build)")

# ---------- nlohmann/json ----------
if(SHERIFF_DEPS_DIR)
  add_library(nlohmann_json INTERFACE)
  target_include_directories(nlohmann_json INTERFACE ${SHERIFF_DEPS_DIR}/json/include)
  add_library(nlohmann_json::nlohmann_json ALIAS nlohmann_json)
else()
  FetchContent_Declare(nlohmann_json
    GIT_REPOSITORY https://github.com/nlohmann/json.git
    GIT_TAG v3.11.3
    GIT_SHALLOW TRUE)
  set(JSON_BuildTests OFF CACHE BOOL "" FORCE)
  FetchContent_MakeAvailable(nlohmann_json)
endif()

# ---------- IXWebSocket (WebSocket client for mock_sheriff) ----------
set(USE_TLS OFF CACHE BOOL "" FORCE)
set(USE_ZLIB OFF CACHE BOOL "" FORCE)
set(USE_OPEN_SSL OFF CACHE BOOL "" FORCE)
if(SHERIFF_DEPS_DIR)
  add_subdirectory(${SHERIFF_DEPS_DIR}/IXWebSocket ${CMAKE_BINARY_DIR}/_deps/ixwebsocket EXCLUDE_FROM_ALL)
else()
  FetchContent_Declare(ixwebsocket
    GIT_REPOSITORY https://github.com/machinezone/IXWebSocket.git
    GIT_TAG v11.4.5
    GIT_SHALLOW TRUE)
  FetchContent_MakeAvailable(ixwebsocket)
endif()

# ---------- Crow (HTTP + WebSocket server) and Asio ----------
if(SHERIFF_DEPS_DIR)
  set(SHERIFF_CROW_INCLUDE ${SHERIFF_DEPS_DIR}/crow/include)
  set(SHERIFF_ASIO_INCLUDE ${SHERIFF_DEPS_DIR}/asio/asio/include)
else()
  # headers only: SOURCE_SUBDIR points to a folder that does not exist, so their own CMake files are not used
  FetchContent_Declare(crow_src
    GIT_REPOSITORY https://github.com/CrowCpp/Crow.git
    GIT_TAG v1.2.0
    GIT_SHALLOW TRUE
    SOURCE_SUBDIR headers-only)
  FetchContent_Declare(asio_src
    GIT_REPOSITORY https://github.com/chriskohlhoff/asio.git
    GIT_TAG asio-1-30-2
    GIT_SHALLOW TRUE
    SOURCE_SUBDIR headers-only)
  FetchContent_MakeAvailable(crow_src asio_src)
  set(SHERIFF_CROW_INCLUDE ${crow_src_SOURCE_DIR}/include)
  set(SHERIFF_ASIO_INCLUDE ${asio_src_SOURCE_DIR}/asio/include)
endif()
# server.h includes "crow_all.h" (the single-header Crow); this small header gives the same thing
set(SHERIFF_GEN_DIR ${CMAKE_BINARY_DIR}/generated)
file(WRITE ${SHERIFF_GEN_DIR}/crow_all.h "#pragma once\n#include \"crow.h\"\n")
add_library(sheriff_crow INTERFACE)
target_include_directories(sheriff_crow INTERFACE ${SHERIFF_GEN_DIR} ${SHERIFF_CROW_INCLUDE} ${SHERIFF_ASIO_INCLUDE})
target_compile_definitions(sheriff_crow INTERFACE ASIO_STANDALONE)
target_link_libraries(sheriff_crow INTERFACE Threads::Threads)
if(WIN32)
  target_compile_definitions(sheriff_crow INTERFACE _WIN32_WINNT=0x0A00)
  target_link_libraries(sheriff_crow INTERFACE ws2_32 mswsock shell32)
endif()

# ---------- SQLite ----------
find_package(SQLite3 QUIET)
if(NOT SQLite3_FOUND)
  message(STATUS "SQLite not found on this computer, downloading it")
  FetchContent_Declare(sqlite_amalgamation
    URL https://www.sqlite.org/2024/sqlite-amalgamation-3450100.zip)
  FetchContent_MakeAvailable(sqlite_amalgamation)
  add_library(sqlite3_local STATIC ${sqlite_amalgamation_SOURCE_DIR}/sqlite3.c)
  target_include_directories(sqlite3_local PUBLIC ${sqlite_amalgamation_SOURCE_DIR})
  target_link_libraries(sqlite3_local PUBLIC Threads::Threads ${CMAKE_DL_LIBS})
  add_library(SQLite::SQLite3 ALIAS sqlite3_local)
endif()

# ---------- warnings ----------
function(sheriff_warnings target)
  if(MSVC)
    target_compile_options(${target} PRIVATE /W4 /utf-8)
    target_compile_definitions(${target} PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS)
  else()
    target_compile_options(${target} PRIVATE -Wall -Wextra)
  endif()
endfunction()

# ---------- part 1: message rules ----------
add_library(sheriff_validator STATIC validator.cpp)
target_include_directories(sheriff_validator PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(sheriff_validator PUBLIC nlohmann_json::nlohmann_json)

add_executable(validator_cli validator_cli.cpp)
target_link_libraries(validator_cli PRIVATE sheriff_validator)

# ---------- part 4: storage, history, mock vehicle ----------
add_library(sheriff_storage STATIC storage.cpp history.cpp)
target_include_directories(sheriff_storage PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(sheriff_storage PUBLIC nlohmann_json::nlohmann_json SQLite::SQLite3 Threads::Threads)
sheriff_warnings(sheriff_storage)

add_executable(sheriff_cli sheriff_cli.cpp)
target_link_libraries(sheriff_cli PRIVATE sheriff_storage sheriff_validator)
sheriff_warnings(sheriff_cli)

add_executable(mock_sheriff mock_sheriff.cpp)
target_link_libraries(mock_sheriff PRIVATE sheriff_validator ixwebsocket Threads::Threads)
sheriff_warnings(mock_sheriff)


# ---------- part 2: server ----------
add_executable(sheriff_server server.cpp)
target_link_libraries(sheriff_server PRIVATE sheriff_storage sheriff_validator sheriff_crow)

# ---------- part 3: vehicle link (POSIX sockets: Linux / Raspberry Pi / macOS) ----------
if(NOT WIN32)
  add_library(sheriff_vehicle_link STATIC vehicle_link.cpp)
  target_include_directories(sheriff_vehicle_link PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
  target_link_libraries(sheriff_vehicle_link PUBLIC sheriff_validator Threads::Threads)

  add_executable(sheriff_vehicle vehicle_main.cpp)
  target_link_libraries(sheriff_vehicle PRIVATE sheriff_vehicle_link)
  sheriff_warnings(sheriff_vehicle)
else()
  message(STATUS "vehicle_link uses POSIX sockets: sheriff_vehicle is built on Linux only")
endif()

# ---------- interactive console demo ----------
add_executable(sheriff_console server_console.cpp)
target_link_libraries(sheriff_console PRIVATE sheriff_validator ixwebsocket Threads::Threads)
sheriff_warnings(sheriff_console)

add_executable(sheriff_demo server_demo.cpp)
target_link_libraries(sheriff_demo PRIVATE sheriff_validator ixwebsocket Threads::Threads)
sheriff_warnings(sheriff_demo)

# ---------- C++ tests (only with -DSHERIFF_BUILD_TESTS=ON; the programs above are built the same without it) ----------
option(SHERIFF_BUILD_TESTS "Build the C++ tests (server_tests)" OFF)
if(SHERIFF_BUILD_TESTS)
  add_executable(server_tests
    tests/test_main.cpp tests/test_tools.cpp
    tests/test_validator.cpp tests/test_storage.cpp tests/test_mock_sheriff.cpp
    tests/test_vehicle_link.cpp tests/test_srv.cpp tests/test_srv_server.cpp)
  target_link_libraries(server_tests PRIVATE sheriff_storage sheriff_validator ixwebsocket Threads::Threads)
  sheriff_warnings(server_tests)
  # the tests run these programs
  add_dependencies(server_tests sheriff_server mock_sheriff sheriff_cli)
  if(NOT WIN32)
    add_dependencies(server_tests sheriff_vehicle)
  endif()

  enable_testing()
  foreach(group test_validator test_storage test_mock_sheriff test_vehicle_link test_srv test_srv_server)
    add_test(NAME ${group} COMMAND server_tests ${group}::)
    set_tests_properties(${group} PROPERTIES RUN_SERIAL TRUE TIMEOUT 1500)   # they measure times, so one by one
  endforeach()
endif()
