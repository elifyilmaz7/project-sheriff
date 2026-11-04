# System Architecture

**Source:** Initial *Project SHERIFF Project Report*, dated October 16, 2026.

## Mission

SHERIFF autonomously detects and pursues a remote-controlled target rover (OUTLAW) and completes a simulated capture sequence.

## Primary feedback loop

```text
Camera -> Image Processing -> Control -> Motors
   ^                                   |
   +------------- Physical world ------+
```

The initial report describes using the detected target's horizontal image position to steer, and the apparent bounding-box width to regulate speed. A larger bounding box indicates a nearer target under the camera-model assumptions. Obstacle sensing contributes to safe behavior.

## Center and digital twin

```text
Onboard Control <-> Communication <-> Server -> Visualization
Simulation / Digital Twin --------------------> Visualization
```

The center is intended to receive live telemetry for monitoring and visualizations. The simulation supports virtual verification and mirrors measurable onboard quantities; the initial design does **not** claim global GPS position tracking.

## Hardware described in the proposal

An onboard computer, front camera on a pan-tilt gimbal, wireless sub-controller, three laser distance sensors, four encoder-equipped drive motors, motor drivers, LiPo power, and a light/siren are listed. Optional ultrasonic sensing is mentioned. Exact product models and final wiring are not yet specified in the report.

## Simulation assumptions, not final hardware guarantees

The report uses a 640×480 virtual camera, 60° horizontal field of view, and 30 Hz loop for its simulation. These values must be validated or replaced through physical-vehicle testing. Do not treat simulation measurements as confirmed real-world performance.
