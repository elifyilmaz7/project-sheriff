# Project SHERIFF 🚓

**Autonomous Police Rover | Vanguard Systems**

Gebze Technical University · CSE 396 – Computer Engineering Project

> **Status:** Active development. The architecture below follows the November 2026 module documentation. Planned capabilities and validation targets are not verified implementation results.

## Overview

Project SHERIFF is a small-scale autonomous rover designed to detect and track a remote-controlled target vehicle named **OUTLAW** in a controlled educational environment. The system combines computer vision, onboard control, embedded hardware, telemetry, a monitoring dashboard and simulation.

The core onboard loop is **Detect → Decide → Drive**. The ground station provides monitoring, mission recording and operator controls without replacing the onboard real-time control loop.

## System Architecture

```mermaid
flowchart LR
    HW[MOD-HW · Hardware] -->|Camera frames| IP[MOD-IP · Image Processing]
    IP -->|Detection data| CTRL[MOD-CTRL · Control]
    HW -->|Sensor feedback| CTRL
    CTRL -->|Actuator commands| HW
    IP --> SRV[MOD-SRV · Server]
    HW --> SRV
    CTRL --> SRV
    SRV <-->|Telemetry and commands| UI[MOD-UI · Visualization]
    SIM[MOD-SIM · Simulation] -.->|Virtual inputs and validation| IP
    SIM -.-> CTRL
```

Communication is integrated into the Server and Hardware modules rather than maintained as a separate module. The Raspberry Pi hosts onboard processing and the vehicle-side network link; the ESP32 handles embedded sensing and actuation. The Server provides WebSocket communication and mission storage.

## Project Modules

| ID | Module | Responsibility | Directory |
|---|---|---|---|
| MOD-IP | Image Processing | Camera processing, YOLOv10 detection and Kalman filtering | [image-processing/](image-processing/) |
| MOD-CTRL | Control | PID control, mission state and obstacle avoidance | [control/](control/) |
| MOD-HW | Hardware | ESP32 firmware, sensors, actuators and hardware safety mechanisms | [hardware/](hardware/) |
| MOD-SRV | Server | Data validation, vehicle connection, telemetry, commands and mission storage | [server/](server/) |
| MOD-UI | Visualization | Live dashboard, digital twin and mission monitoring | [visualization/](visualization/) |
| MOD-SIM | Simulation | Webots environment and offline validation | [simulation/](simulation/) |

## Repository Structure

The following is the target organization. Test and workflow directories are added as their implementations become available.

```text
project-sheriff/
├── .github/
│   └── workflows/
├── image-processing/
│   ├── README.md
│   └── tests/
├── control/
│   ├── README.md
│   ├── pid.py
│   └── tests/
├── hardware/
│   ├── README.md
│   └── tests/
├── server/
│   ├── README.md
│   ├── schemas.py
│   ├── validator.py
│   └── tests/
├── visualization/
│   ├── README.md
│   └── tests/
├── simulation/
│   ├── README.md
│   ├── worlds/
│   └── tests/
├── tests/
│   ├── integration/
│   └── fixtures/
├── docs/
│   └── reports/
├── requirements.txt
├── requirements-dev.txt
├── CONTRIBUTING.md
└── README.md
```

## Testing and Code Analysis

Each module should be independently testable without waiting for other modules to be completed. Module teams maintain their own tests and use mock inputs or fixtures where appropriate. Shared integration tests belong in `tests/integration/`.

| Module | Verification scope |
|---|---|
| MOD-IP | Detection accuracy, robustness and inference performance |
| MOD-CTRL | PID behavior, boundary conditions and safe stopping |
| MOD-HW | Sensor interfaces, firmware checks and hardware fail-safe verification |
| MOD-SRV | Schema validation, connection handling, command acknowledgements and storage |
| MOD-UI | Telemetry rendering, dashboard behavior and connection status |
| MOD-SIM | Simulation scenarios and offline algorithm validation |

### Planned analysis tools

| Tool | Purpose |
|---|---|
| Ruff | Python static analysis and linting |
| Bandit | Python security checks |
| Pytest | Automated Python tests |
| pytest-cov | Python test coverage reports |
| GitHub Actions | Automated checks on pushes and pull requests |

Firmware, UI and simulation checks will use module-specific tools as their environments are established. Physical hardware checks and device-specific benchmarks must be recorded separately from ordinary CI results.

Analysis tools and coverage reporting are planned; their presence in this README does not mean they are already configured or passing.

## Getting Started

```bash
git clone https://github.com/elifyilmaz7/project-sheriff.git
cd project-sheriff
python -m venv .venv
```

Activate the virtual environment:

```powershell
# Windows PowerShell
.\.venv\Scripts\Activate.ps1
```

```bash
# macOS / Linux
source .venv/bin/activate
```

Install the current Python dependencies:

```bash
python -m pip install -r requirements.txt
```

Once the development dependencies and tests are added, install and run them using the instructions in the relevant module README.

## Documentation

- [Initial project report](docs/reports/Project_SHERIFF_Report_initial.pdf)
- Updated module documentation: `SHERIFF_Module_Documentation_Updated.pdf` (to be added under `docs/reports/`).
- [Architecture and data flow](docs/architecture.md)
- [Integration decisions and interfaces](docs/integration.md)
- [Milestones and open decisions](docs/milestones.md)
- [Contribution guide](CONTRIBUTING.md)

The updated module documentation takes precedence where earlier project documents differ.

## Contributing

Work on a dedicated branch, keep changes within the relevant module, add tests for new behavior, and open a pull request for review. Use the module IDs (MOD-IP, MOD-CTRL, MOD-HW, MOD-SRV, MOD-UI, MOD-SIM) to identify tasks and test responsibilities. See [CONTRIBUTING.md](CONTRIBUTING.md) for the existing contribution guidelines.

## Team

Developed by **Vanguard Systems**:

Altan Berdan Taşçıoğlu · Ayşe Durmaz · Barış Kaya · Elif Yılmaz · Emine Türkmen · Harsha Kumari Ramnani · Mehmet Ali Gür · Muhammet Fatih Albayın · Ozan Ocak · Umme Hani

## Project Status

This repository contains an educational engineering project in active development. Simulation results, proposed specifications and physical test results should be clearly distinguished in all reports.

