# Server

**Scope:** Receive and process rover information for the center and make suitable data available to Visualization and Digital Twin components.

The server code is C++17. The tests (`tests/`) are in C++ (`server_tests`) and in Python (pytest); both test the
compiled C++ code. The same tests have the same names; new tests are only in C++.

## Files

| File | Part | What it is |
|---|---|---|
| `schemas.h`, `validator.h/.cpp` | 1 | message formats and the validator |
| `server.h/.cpp` | 2 | the ground-station server (Crow): `/ws/vehicle`, `/ws/ui`, `/ws/replay`, `/health`, `/status`, `/missions` |
| `vehicle_link.h/.cpp`, `vehicle_main.cpp` | 3 | the vehicle side of the link (Raspberry Pi); `sheriff_vehicle` runs it with a simulated onboard |
| `storage.h/.cpp`, `history.h/.cpp` | 4 | SQLite storage, mission summaries, replay |
| `mock_sheriff.h`, `mock_sheriff.cpp` | 4 | fake vehicle for tests and demos |
| `sheriff_cli.cpp` | 4 | storage / history / validator as a JSON-lines tool, used by the Python tests |
| `server_console.cpp`, `server_demo.cpp` | – | interactive demo and the six SRV scenarios as a demo |
| `tests/*.cpp`, `tests/*.h` | – | the SRV-T1 … SRV-T7 tests in C++ (`server_tests`) |
| `tests/*.py` | – | the older version of the tests in Python (pytest) |

## Build

Needs CMake ≥ 3.20 and a C++17 compiler (Visual Studio 2022 on Windows, g++ on Linux / Raspberry Pi).
The first build downloads nlohmann/json, IXWebSocket, Crow and Asio (and SQLite if it is not installed).

```
cmake -S server -B server/build
cmake --build server/build --config Release
```

With MSYS2 / MinGW (g++) instead of Visual Studio:

```
cmake -S server -B server/build -G "MinGW Makefiles"
cmake --build server/build
```

Git and CMake must be installed either way (the first build downloads the libraries).

`vehicle_link.cpp` uses POSIX sockets, so `sheriff_vehicle` is built on Linux / Raspberry Pi / macOS only.

## Run

```
server/build/sheriff_server --port 8000 --key MYKEY            # or set SHERIFF_KEY; --db PATH for the database
server/build/mock_sheriff --url "ws://127.0.0.1:8000/ws/vehicle?key=MYKEY" --auto-start
server/build/sheriff_vehicle --url ws://127.0.0.1:8000/ws/vehicle --key MYKEY   # Linux / Pi
```

With Visual Studio the programs are in `server/build/Release/`, with MinGW in `server/build/`.

Demos (start a server with its own database first, so `sheriff.db` is not touched):

```
server/build/sheriff_server --port 8124 --key demo --db console.db
server/build/sheriff_console --port 8124 --key demo        # you type operator commands; "help" lists them

server/build/sheriff_server --port 8123 --key demo --db demo.db
server/build/sheriff_demo --port 8123 --key demo           # six scenarios, results as CSV in demo_results/
```

Replay a saved mission to the digital twin: `ws://HOST:8000/ws/replay?id=N&key=KEY&speed=2`
(`speed` 1 = real time, 0 = as fast as possible; the last message is `{"type": "replay_done"}`).

## Test

C++ (nothing else to install; the tests are only built with `SHERIFF_BUILD_TESTS=ON`):

```
cmake -S server -B server/build -DSHERIFF_BUILD_TESTS=ON
cmake --build server/build --config Release
server/build/server_tests                 # all tests, about 2 minutes (Visual Studio: server/build/Release/server_tests)
server/build/server_tests test_storage    # only the tests with this text in their name; --list shows the names
```

or with CTest: `ctest --test-dir server/build -C Release --output-on-failure`.
`test_vehicle_link` runs on Linux / Raspberry Pi / macOS only. `SRV_T3_SECONDS=600` gives the full 10-minute load test.

Python:

```
pip install -r requirements.txt          # only pytest
pytest -q server/tests
```

The tests look for the programs in `server/build` (or `server/build/Release`, `server/build/Debug`);
another folder can be given with `SHERIFF_BUILD_DIR`.

Define API routes and telemetry format collaboratively in `../docs/integration.md` before treating them as a stable interface.
