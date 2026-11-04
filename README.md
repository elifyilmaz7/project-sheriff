# Project SHERIFF 🚓

**An autonomous pursuit rover project by Vanguard Systems**

> **Status:** Early development / initial project structure. This repository reflects the team's initial project report dated October 16, 2026. Hardware specifications, software interfaces, and implementation details may change during development.

## Overview

Project SHERIFF is a small-scale autonomous police rover designed to detect, pursue, and complete a simulated capture of a remote-controlled target vehicle named **OUTLAW**. SHERIFF uses a camera and onboard processing to track its target while responding to obstacles. A connected center is intended to monitor vehicle data and provide visualization and digital-twin views.

The project's main idea is **See → Decide → Drive → Capture**.

## System architecture

```text
OUTLAW (remote-controlled target)
              |
              v
SHERIFF Camera -> Image Processing -> Control -> Motors
                                         |
                                    Communication
                                         |
                                       Server
                                         |
                                   Visualization (UI)

Simulation / Digital Twin <----> development, verification and visualization
```

The camera-to-control-to-motors loop is intended to run onboard; server and visualization support monitoring rather than replacing the rover's real-time decision loop.

## Project modules

| Module | Purpose | Folder |
|---|---|---|
| Hardware | Chassis, motors, power, sensors and camera integration | [`hardware/`](hardware/) |
| Image Processing | Target detection and image-based position estimation | [`image-processing/`](image-processing/) |
| Control | Steering, speed and obstacle-avoidance decisions | [`control/`](control/) |
| Communication | Wireless data exchange between rover and center | [`communication/`](communication/) |
| Server | Receive and process rover data for the center | [`server/`](server/) |
| Visualization (UI) | Display live vehicle state and telemetry | [`visualization/`](visualization/) |
| Simulation Environment | Digital twin and virtual testing | [`simulation/`](simulation/) |

## Proposed repository layout

```text
project-sheriff/
├── README.md
├── CONTRIBUTING.md
├── .gitignore
├── docs/
│   ├── README.md
│   ├── architecture.md
│   ├── milestones.md
│   ├── integration.md
│   └── reports/
│       └── Project_SHERIFF_Report_initial.pdf
├── hardware/
├── image-processing/
├── control/
├── communication/
├── server/
├── visualization/
├── simulation/
└── tests/
```

Every module contains a README explaining its scope and where implementation files can be added. The directory names are organizational suggestions, not finalized technology choices.

## Mission flow

1. **Acquire:** Find the target in the camera image.
2. **Pursuit:** Keep tracking and approaching the target.
3. **Approach:** Reduce speed as the target appears closer.
4. **Align:** Align the rover with the target.
5. **Document:** Record the simulated capture event.
6. **Notify:** Raise an alert (e.g., lights/siren in the physical design).

This sequence is described in the initial simulation report; it is not a claim that physical-vehicle integration is complete.

## Getting started

1. Clone the repository.
   ```bash
   git clone https://github.com/YOUR-ORG/project-sheriff.git
   cd project-sheriff
   ```
2. Read [`docs/architecture.md`](docs/architecture.md) and the relevant module README.
3. Follow [`CONTRIBUTING.md`](CONTRIBUTING.md) before adding code.
4. Add module-specific setup instructions and dependency files when the technology stack has been agreed on.

**Note:** The clone URL is a placeholder. Replace `YOUR-ORG` with the actual GitHub owner.

## Documentation

- [Initial project report](docs/reports/Project_SHERIFF_Report_initial.pdf)
- [Architecture and data flow](docs/architecture.md)
- [Integration decisions and interfaces](docs/integration.md)
- [Milestones and open decisions](docs/milestones.md)
- [Contribution guide](CONTRIBUTING.md)

## Team

Developed by **Vanguard Systems**, a ten-person team:

Altan Berdan Taşçıoğlu · Ayşe Durmaz · Barış Kaya · Elif Yılmaz · Emine Türkmen · Harsha Kumari Ramnani · Mehmet Ali Gür · Muhammet Fatih Albayın · Ozan Ocak · Umme Hani

Module assignments are recorded in the initial report and can evolve as the work progresses.

## Project status and credits

This is an educational engineering project in active development. The preliminary report includes simulation results, assumptions, and a representative rover illustration; these should not be presented as verified physical tests or a finalized hardware build. See the included report for details.
