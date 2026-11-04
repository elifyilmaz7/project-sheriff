# Integration and Interface Decisions

This document is a **planning checklist**, not an implemented API contract. The initial report specifies the high-level data flow but **does not define** transport protocols, API endpoints, concrete message schemas, or programming languages.

## Interfaces to agree on

| Interface | Questions to decide | Owners to coordinate |
|---|---|---|
| Camera -> Image Processing | Input frame format, resolution, frame rate | Hardware, Image Processing |
| Image Processing -> Control | Target bounding box, confidence, timestamp, target-lost behavior | Image Processing, Control |
| Sensors -> Control | Distance units, sensor validity, update rate | Hardware, Control |
| Control -> Motors | Speed/steering commands, limits, emergency stop | Control, Hardware |
| Rover <-> Center | Wireless protocol, reconnects, command boundaries, timestamps | Communication, Server |
| Server -> UI | Telemetry fields, refresh rate, connection status | Server, Visualization |
| Simulation -> Integration | Simulated vs real telemetry compatibility | Simulation, Server, Visualization |

## Suggested future message categories (not yet finalized)

- `telemetry`: battery, motor/encoder speeds, detected target, rover state, sensor values
- `status`: module health, connection status, warnings
- `event`: target acquired/lost, mission phase changes, capture notification

**Important:** Choose and document names, units, data types, timestamps, and error behavior together before coding across modules.

## Connectivity and safety questions

Decide how the rover behaves if the center disconnects, how messages are authenticated, what is logged, and how an emergency stop is enforced. The center should not be assumed to replace onboard real-time control.
