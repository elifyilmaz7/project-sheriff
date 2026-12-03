import React, { useEffect, useMemo, useRef, useState } from 'react';
import * as THREE from 'three';
import { useTelemetry } from '../core/TelemetryProvider';
import type { TelemetryInputPacket } from '../types/sheriff';
import './DigitalTwinPanel.css';

type CameraViewPreset = 'CHASE' | 'TOP' | 'SIDE';

// Physical & optical constants from SHERIFF Module Documentation (Sections 3.2, 3.3, 5.5, 6.4)
const CHASSIS_LENGTH_M = 0.26;
const CHASSIS_WIDTH_M = 0.165;
const TRACK_WIDTH_M = 0.2; // T = 0.20 m (Section 3.3.1)
const WHEEL_RADIUS_M = 0.033;
const WHEEL_WIDTH_M = 0.024;
const CAMERA_HFOV_DEG = 60; // 640x480, 60 deg horizontal FOV (Sections 3.2.2, 6.4)
const CAMERA_VFOV_DEG = 45; // 4:3 aspect ratio
const TOF_ANGLES_DEG: readonly [number, number, number] = [-35, 0, 35]; // Left, Center, Right (Section 3.2.1)
const TOF_MAX_RANGE_MM = 2000; // 50-2000 mm valid range, >2000 mm is null (Section 3.5.2)

const UI_T2_SAMPLE: TelemetryInputPacket = {
  type: 'telemetry',
  source: 'sim',
  seq: 999,
  t: 10.0,
  phase: 'PURSUIT',
  visible: true,
  det_source: 'YOLO',
  err_x: 0,
  ex_norm: 0,
  w: 140,
  conf: 0.95,
  target_dist_m: 1.2,
  pan_deg: -25,
  heading_err_deg: -25,
  target_heading_deg: null,
  vl_ref: 0.85,
  vr_ref: 0.85,
  vl: 0.85,
  vr: 0.85,
  motors_m4: [0.85, 0.85, 0.85, 0.85],
  tof: [400, 250, null],
  battery_v: 11.8,
  wd: 0,
  capture_count_s: 0,
};

function computeBearingDeg(pkt: TelemetryInputPacket): number {
  const norm =
    pkt.ex_norm !== null
      ? pkt.ex_norm
      : pkt.err_x !== null
      ? pkt.err_x / 320
      : 0;
  const clampedNorm = Math.max(-1, Math.min(1, norm));
  const halfFovRad = THREE.MathUtils.degToRad(CAMERA_HFOV_DEG / 2);
  const aErrRad = Math.atan(clampedNorm * Math.tan(halfFovRad));
  return pkt.pan_deg + THREE.MathUtils.radToDeg(aErrRad);
}

function buildFrustumGeometry(lengthM: number, hFovDeg: number, vFovDeg: number): THREE.BufferGeometry {
  const halfW = Math.tan(THREE.MathUtils.degToRad(hFovDeg / 2)) * lengthM;
  const halfH = Math.tan(THREE.MathUtils.degToRad(vFovDeg / 2)) * lengthM;

  // Apex at local origin (0,0,0), opening forward along -Z
  const apex = [0, 0, 0];
  const tl = [-halfW, halfH, -lengthM];
  const tr = [halfW, halfH, -lengthM];
  const br = [halfW, -halfH, -lengthM];
  const bl = [-halfW, -halfH, -lengthM];

  const vertices = new Float32Array([
    ...apex, ...tl, ...tr,
    ...apex, ...tr, ...br,
    ...apex, ...br, ...bl,
    ...apex, ...bl, ...tl,
    ...tl, ...bl, ...br,
    ...tl, ...br, ...tr,
  ]);

  const geo = new THREE.BufferGeometry();
  geo.setAttribute('position', new THREE.BufferAttribute(vertices, 3));
  geo.computeVertexNormals();
  return geo;
}

export const DigitalTwinPanel: React.FC = () => {
  const { latest, lastSentCmd } = useTelemetry();

  const [uiT2Active, setUiT2Active] = useState<boolean>(false);
  const [showMjpeg, setShowMjpeg] = useState<boolean>(false);
  const [mjpegUrl, setMjpegUrl] = useState<string>('http://localhost:8000/video_feed');
  const [mjpegConnected, setMjpegConnected] = useState<boolean>(false);
  const [viewPreset, setViewPreset] = useState<CameraViewPreset>('CHASE');
  const [webglError, setWebglError] = useState<string | null>(null);

  const activePacket = uiT2Active ? UI_T2_SAMPLE : latest;
  const latestRef = useRef<TelemetryInputPacket | null>(activePacket);
  latestRef.current = activePacket;

  const servoOverrideActive =
    lastSentCmd?.type === 'SERVO_OVERRIDE' && Boolean(lastSentCmd.servo_override_en);
  const overrideRef = useRef<boolean>(servoOverrideActive);
  overrideRef.current = servoOverrideActive;

  const containerRef = useRef<HTMLDivElement | null>(null);
  const orbitRef = useRef<{
    azimuth: number;
    polar: number;
    distance: number;
    target: THREE.Vector3;
  }>({
    azimuth: 0.42,
    polar: 0.88,
    distance: 2.35,
    target: new THREE.Vector3(0, 0.08, -0.55),
  });

  const applyCameraPreset = (preset: CameraViewPreset) => {
    setViewPreset(preset);
    if (preset === 'TOP') {
      orbitRef.current.azimuth = 0;
      orbitRef.current.polar = 0.06;
      orbitRef.current.distance = 2.8;
      orbitRef.current.target.set(0, 0, -0.65);
    } else if (preset === 'SIDE') {
      orbitRef.current.azimuth = Math.PI / 2;
      orbitRef.current.polar = 1.25;
      orbitRef.current.distance = 2.4;
      orbitRef.current.target.set(0, 0.1, -0.6);
    } else {
      orbitRef.current.azimuth = 0.42;
      orbitRef.current.polar = 0.88;
      orbitRef.current.distance = 2.35;
      orbitRef.current.target.set(0, 0.08, -0.55);
    }
  };

  useEffect(() => {
    const host = containerRef.current;
    if (!host) return;

    const scene = new THREE.Scene();
    scene.background = new THREE.Color('#070b14');
    scene.fog = new THREE.Fog('#070b14', 4.5, 9.5);

    const camera = new THREE.PerspectiveCamera(
      48,
      Math.max(1, host.clientWidth) / Math.max(1, host.clientHeight),
      0.05,
      30
    );

    let renderer: THREE.WebGLRenderer;
     try {
       renderer = new THREE.WebGLRenderer({ antialias: true, powerPreference: 'high-performance' });
     } catch {
       try {
         renderer = new THREE.WebGLRenderer({
           antialias: false,
           failIfMajorPerformanceCaveat: false,
         });
       } catch (err) {
         setWebglError(err instanceof Error ? err.message : 'WebGL context unavailable');
         return;
       }
     }
     setWebglError(null);
    
    renderer.setPixelRatio(Math.min(window.devicePixelRatio, 2));
    renderer.setSize(host.clientWidth, host.clientHeight);
    host.appendChild(renderer.domElement);

    // Lighting
    const ambientLight = new THREE.AmbientLight('#cbd5e1', 1.15);
    scene.add(ambientLight);

    const dirLight = new THREE.DirectionalLight('#ffffff', 1.4);
    dirLight.position.set(2.2, 3.8, 2.0);
    scene.add(dirLight);

    const rimLight = new THREE.DirectionalLight('#38bdf8', 0.65);
    rimLight.position.set(-2.5, 2.0, -3.0);
    scene.add(rimLight);

    // Local-frame ground grid (0.5 m step) & concentric range rings (0.5m, 1.0m, 1.5m, 2.0m ToF max)
    const gridHelper = new THREE.GridHelper(6, 12, '#1e3a5f', '#132036');
    scene.add(gridHelper);

    const ringRadii = [0.5, 1.0, 1.5, 2.0];
    const ringGeometries: THREE.BufferGeometry[] = [];
    const ringMaterials: THREE.Material[] = [];
    ringRadii.forEach((radius, idx) => {
      const ringGeo = new THREE.RingGeometry(radius - 0.005, radius + 0.005, 64);
      ringGeo.rotateX(-Math.PI / 2);
      const ringMat = new THREE.MeshBasicMaterial({
        color: idx === 3 ? '#0284c7' : '#1e293b',
        side: THREE.DoubleSide,
        transparent: true,
        opacity: idx === 3 ? 0.55 : 0.45,
      });
      ringGeometries.push(ringGeo);
      ringMaterials.push(ringMat);
      const ringMesh = new THREE.Mesh(ringGeo, ringMat);
      ringMesh.position.y = 0.002;
      scene.add(ringMesh);
    });

    // Forward heading axis line (-Z)
    const axisPoints = [new THREE.Vector3(0, 0.004, 0), new THREE.Vector3(0, 0.004, -2.6)];
    const axisGeo = new THREE.BufferGeometry().setFromPoints(axisPoints);
    const axisMat = new THREE.LineBasicMaterial({ color: '#38bdf8', transparent: true, opacity: 0.45 });
    const axisLine = new THREE.Line(axisGeo, axisMat);
    scene.add(axisLine);

    // --- SHERIFF 3D CHASSIS AT LOCAL ORIGIN (0, 0, 0) ---
    const sheriffGroup = new THREE.Group();
    scene.add(sheriffGroup);

    // Lower deck + Upper deck (dual-deck chassis, Section 3.3.1)
    const lowerDeckGeo = new THREE.BoxGeometry(CHASSIS_WIDTH_M, 0.022, CHASSIS_LENGTH_M);
    const lowerDeckMat = new THREE.MeshStandardMaterial({
      color: '#1e293b',
      metalness: 0.35,
      roughness: 0.55,
    });
    const lowerDeck = new THREE.Mesh(lowerDeckGeo, lowerDeckMat);
    lowerDeck.position.y = 0.042;
    sheriffGroup.add(lowerDeck);

    const upperDeckGeo = new THREE.BoxGeometry(CHASSIS_WIDTH_M * 0.92, 0.016, CHASSIS_LENGTH_M * 0.86);
    const upperDeckMat = new THREE.MeshStandardMaterial({
      color: '#0f172a',
      metalness: 0.45,
      roughness: 0.45,
    });
    const upperDeck = new THREE.Mesh(upperDeckGeo, upperDeckMat);
    upperDeck.position.y = 0.082;
    sheriffGroup.add(upperDeck);

    // Armored 3D-printed front bumper (Section 3.3.1)
    const bumperGeo = new THREE.BoxGeometry(CHASSIS_WIDTH_M + 0.02, 0.028, 0.024);
    const bumperMat = new THREE.MeshStandardMaterial({
      color: '#38bdf8',
      metalness: 0.25,
      roughness: 0.4,
    });
    const bumper = new THREE.Mesh(bumperGeo, bumperMat);
    bumper.position.set(0, 0.044, -CHASSIS_LENGTH_M / 2 - 0.008);
    sheriffGroup.add(bumper);

    // Police light bar (strobes red/blue during NOTIFY phase, Section 3.2.2)
    const lightBarLeftMat = new THREE.MeshBasicMaterial({ color: '#1d4ed8' });
    const lightBarRightMat = new THREE.MeshBasicMaterial({ color: '#b91c1c' });
    const lightPodGeo = new THREE.BoxGeometry(0.055, 0.014, 0.02);

    const lightLeft = new THREE.Mesh(lightPodGeo, lightBarLeftMat);
    lightLeft.position.set(-0.032, 0.098, 0.055);
    sheriffGroup.add(lightLeft);

    const lightRight = new THREE.Mesh(lightPodGeo, lightBarRightMat);
    lightRight.position.set(0.032, 0.098, 0.055);
    sheriffGroup.add(lightRight);

    // 4 Individual Wheels: motors_m4 = [FL, BL, FR, BR] (Section 3.5.3, 5.6)
    const wheelGeo = new THREE.CylinderGeometry(
      WHEEL_RADIUS_M,
      WHEEL_RADIUS_M,
      WHEEL_WIDTH_M,
      20
    );
    wheelGeo.rotateZ(Math.PI / 2);

    const tireMat = new THREE.MeshStandardMaterial({
      color: '#111827',
      roughness: 0.85,
      metalness: 0.1,
    });
    const spokeGeo = new THREE.BoxGeometry(WHEEL_WIDTH_M + 0.003, WHEEL_RADIUS_M * 1.75, 0.008);
    const spokeMat = new THREE.MeshBasicMaterial({ color: '#38bdf8' });

    const halfTrack = TRACK_WIDTH_M / 2;
    const axleZ = CHASSIS_LENGTH_M * 0.34;
    const wheelCoords: [number, number, number][] = [
      [-halfTrack, WHEEL_RADIUS_M, -axleZ], // FL (index 0)
      [-halfTrack, WHEEL_RADIUS_M, axleZ],  // BL (index 1)
      [halfTrack, WHEEL_RADIUS_M, -axleZ],  // FR (index 2)
      [halfTrack, WHEEL_RADIUS_M, axleZ],   // BR (index 3)
    ];

    const wheelPivots: THREE.Group[] = wheelCoords.map(([wx, wy, wz]) => {
      const pivot = new THREE.Group();
      pivot.position.set(wx, wy, wz);
      const tire = new THREE.Mesh(wheelGeo, tireMat);
      const spoke = new THREE.Mesh(spokeGeo, spokeMat);
      pivot.add(tire);
      pivot.add(spoke);
      sheriffGroup.add(pivot);
      return pivot;
    });

    // --- 1D CAMERA PAN GIMBAL & 60° FOV FRUSTUM (Sections 3.3.1, 3.5.1, 5.3, 5.5) ---
    const turretPivot = new THREE.Group();
    turretPivot.position.set(0, 0.105, -CHASSIS_LENGTH_M * 0.28);
    sheriffGroup.add(turretPivot);

    const camBodyGeo = new THREE.BoxGeometry(0.036, 0.026, 0.032);
    const camBodyMat = new THREE.MeshStandardMaterial({ color: '#e2e8f0', roughness: 0.35 });
    const camBody = new THREE.Mesh(camBodyGeo, camBodyMat);
    turretPivot.add(camBody);

    const lensGeo = new THREE.CylinderGeometry(0.009, 0.009, 0.016, 16);
    lensGeo.rotateX(Math.PI / 2);
    const lensMat = new THREE.MeshStandardMaterial({ color: '#0284c7', metalness: 0.8, roughness: 0.2 });
    const lens = new THREE.Mesh(lensGeo, lensMat);
    lens.position.set(0, 0, -0.02);
    turretPivot.add(lens);

    const frustumGeo = buildFrustumGeometry(1.65, CAMERA_HFOV_DEG, CAMERA_VFOV_DEG);
    const frustumMat = new THREE.MeshBasicMaterial({
      color: '#38bdf8',
      transparent: true,
      opacity: 0.11,
      side: THREE.DoubleSide,
      depthWrite: false,
    });
    const frustumMesh = new THREE.Mesh(frustumGeo, frustumMat);
    frustumMesh.position.set(0, 0, -0.022);
    turretPivot.add(frustumMesh);

    const frustumEdgesGeo = new THREE.EdgesGeometry(frustumGeo);
    const frustumEdgesMat = new THREE.LineBasicMaterial({
      color: '#38bdf8',
      transparent: true,
      opacity: 0.55,
    });
    const frustumEdges = new THREE.LineSegments(frustumEdgesGeo, frustumEdgesMat);
    frustumEdges.position.copy(frustumMesh.position);
    turretPivot.add(frustumEdges);

    // --- TRIPLE ToF SENSORS & 3D OBSTACLE WALL SEGMENTS (-35°, 0°, +35°) ---
    const tofOriginZ = -CHASSIS_LENGTH_M / 2 - 0.018;
    const tofOriginY = 0.045;

    const beamGeo = new THREE.CylinderGeometry(0.003, 0.003, 1, 8);
    beamGeo.rotateX(Math.PI / 2);
    const wallGeo = new THREE.BoxGeometry(1, 0.16, 0.025);

    const tofVisuals = TOF_ANGLES_DEG.map(() => {
      const beamMat = new THREE.MeshBasicMaterial({
        color: '#38bdf8',
        transparent: true,
        opacity: 0.7,
      });
      const wallMat = new THREE.MeshStandardMaterial({
        color: '#38bdf8',
        emissive: '#0284c7',
        emissiveIntensity: 0.35,
        transparent: true,
        opacity: 0.78,
      });
      const beamMesh = new THREE.Mesh(beamGeo, beamMat);
      const wallMesh = new THREE.Mesh(wallGeo, wallMat);
      beamMesh.visible = false;
      wallMesh.visible = false;
      scene.add(beamMesh);
      scene.add(wallMesh);
      return { beamMesh, beamMat, wallMesh, wallMat };
    });

    // --- OUTLAW TARGET VEHICLE (Rendered at polar coordinates when visible === true) ---
    const outlawGroup = new THREE.Group();
    outlawGroup.visible = false;
    scene.add(outlawGroup);

    const outlawBodyGeo = new THREE.BoxGeometry(0.17, 0.055, 0.27);
    const outlawBodyMat = new THREE.MeshStandardMaterial({
      color: '#ef4444',
      roughness: 0.4,
      metalness: 0.25,
    });
    const outlawBody = new THREE.Mesh(outlawBodyGeo, outlawBodyMat);
    outlawBody.position.y = 0.048;
    outlawGroup.add(outlawBody);

    // Rear high-contrast 100mm x 100mm target marker (Section 3.3.2)
    const markerGeo = new THREE.BoxGeometry(0.1, 0.1, 0.01);
    const markerMat = new THREE.MeshBasicMaterial({ color: '#facc15' });
    const markerMesh = new THREE.Mesh(markerGeo, markerMat);
    markerMesh.position.set(0, 0.075, 0.138);
    outlawGroup.add(markerMesh);

    // Lock ring beneath OUTLAW
    const lockRingGeo = new THREE.RingGeometry(0.17, 0.2, 32);
    lockRingGeo.rotateX(-Math.PI / 2);
    const lockRingMat = new THREE.MeshBasicMaterial({
      color: '#10b981',
      side: THREE.DoubleSide,
      transparent: true,
      opacity: 0.85,
    });
    const lockRing = new THREE.Mesh(lockRingGeo, lockRingMat);
    lockRing.position.y = 0.005;
    outlawGroup.add(lockRing);

    // --- MOUSE ORBIT & ZOOM HANDLERS ---
    let isDragging = false;
    let prevX = 0;
    let prevY = 0;

    const onPointerDown = (e: PointerEvent) => {
      isDragging = true;
      prevX = e.clientX;
      prevY = e.clientY;
      host.setPointerCapture(e.pointerId);
    };

    const onPointerMove = (e: PointerEvent) => {
      if (!isDragging) return;
      const dx = e.clientX - prevX;
      const dy = e.clientY - prevY;
      prevX = e.clientX;
      prevY = e.clientY;
      orbitRef.current.azimuth -= dx * 0.008;
      orbitRef.current.polar = Math.max(
        0.06,
        Math.min(Math.PI / 2 - 0.04, orbitRef.current.polar - dy * 0.008)
      );
    };

    const onPointerUp = (e: PointerEvent) => {
      if (isDragging) {
        isDragging = false;
        host.releasePointerCapture(e.pointerId);
      }
    };

    const onWheel = (e: WheelEvent) => {
      e.preventDefault();
      orbitRef.current.distance = Math.max(
        0.75,
        Math.min(6.5, orbitRef.current.distance + e.deltaY * 0.0018)
      );
    };

    host.addEventListener('pointerdown', onPointerDown);
    host.addEventListener('pointermove', onPointerMove);
    host.addEventListener('pointerup', onPointerUp);
    host.addEventListener('wheel', onWheel, { passive: false });

    // ResizeObserver for responsive 2x2 grid
    const resizeObserver = new ResizeObserver(() => {
      if (!host) return;
      const w = Math.max(1, host.clientWidth);
      const h = Math.max(1, host.clientHeight);
      camera.aspect = w / h;
      camera.updateProjectionMatrix();
      renderer.setSize(w, h);
    });
    resizeObserver.observe(host);

    // --- 60 FPS RENDER & KINEMATIC SYNC LOOP ---
    let animFrameId = 0;
    let lastTime = performance.now();

    const renderLoop = (now: number) => {
      const dt = Math.min(0.1, (now - lastTime) / 1000);
      lastTime = now;

      const pkt = latestRef.current;

      // Update orbit camera position
      const { azimuth, polar, distance, target } = orbitRef.current;
      camera.position.set(
        target.x + distance * Math.sin(polar) * Math.sin(azimuth),
        target.y + distance * Math.cos(polar),
        target.z + distance * Math.sin(polar) * Math.cos(azimuth)
      );
      camera.lookAt(target);

      if (pkt) {
        // 1. Rotate 4 wheels according to motors_m4 [FL, BL, FR, BR] (m/s)
        for (let i = 0; i < 4; i++) {
          const v = pkt.motors_m4[i] ?? 0;
          wheelPivots[i].rotation.x -= (v / WHEEL_RADIUS_M) * dt;
        }

        // 2. Rotate 1D camera pan gimbal (-75 to +75 deg; negative = Left)
        const clampedPan = Math.max(-75, Math.min(75, pkt.pan_deg));
        turretPivot.rotation.y = -THREE.MathUtils.degToRad(clampedPan);

        // Frustum color feedback by state / override
        if (overrideRef.current) {
          frustumMat.color.set('#a855f7');
          frustumEdgesMat.color.set('#c084fc');
        } else if (!pkt.visible || pkt.phase === 'LOST') {
          frustumMat.color.set('#ef4444');
          frustumEdgesMat.color.set('#f87171');
        } else if (pkt.det_source === 'KALMAN') {
          frustumMat.color.set('#f59e0b');
          frustumEdgesMat.color.set('#fbbf24');
        } else {
          frustumMat.color.set('#10b981');
          frustumEdgesMat.color.set('#34d399');
        }

        // 3. Police strobe bar during NOTIFY phase (Section 3.2.2)
        if (pkt.phase === 'NOTIFY') {
          const flash = Math.floor(now / 140) % 2 === 0;
          lightBarLeftMat.color.set(flash ? '#3b82f6' : '#1e3a8a');
          lightBarRightMat.color.set(flash ? '#991b1b' : '#ef4444');
        } else {
          lightBarLeftMat.color.set('#1d4ed8');
          lightBarRightMat.color.set('#991b1b');
        }

        // 4. OUTLAW target vehicle pose at polar coordinates (target_dist_m, pan_deg + a_err)
        if (pkt.visible && pkt.target_dist_m !== null && pkt.target_dist_m > 0) {
          outlawGroup.visible = true;
          const bearingDeg = computeBearingDeg(pkt);
          const bearingRad = THREE.MathUtils.degToRad(bearingDeg);
          const distM = pkt.target_dist_m;

          outlawGroup.position.set(
            Math.sin(bearingRad) * distM,
            0,
            -Math.cos(bearingRad) * distM
          );

          if (pkt.target_heading_deg !== null) {
            outlawGroup.rotation.y = -THREE.MathUtils.degToRad(pkt.target_heading_deg);
          } else {
            outlawGroup.rotation.y = -bearingRad;
          }

          if (pkt.det_source === 'KALMAN') {
            lockRingMat.color.set('#f59e0b');
            outlawBodyMat.transparent = true;
            outlawBodyMat.opacity = 0.65;
          } else {
            lockRingMat.color.set('#10b981');
            outlawBodyMat.transparent = false;
            outlawBodyMat.opacity = 1.0;
          }
        } else {
          outlawGroup.visible = false;
        }

        // 5. Triple ToF sensors & 3D obstacle wall segments (-35°, 0°, +35°; mm -> m)
        TOF_ANGLES_DEG.forEach((angleDeg, idx) => {
          const visual = tofVisuals[idx];
          const rangeMm = pkt.tof[idx];

          if (rangeMm === null || rangeMm === undefined || rangeMm < 0 || rangeMm > TOF_MAX_RANGE_MM) {
            visual.beamMesh.visible = false;
            visual.wallMesh.visible = false;
            return;
          }

          const distM = Math.max(0.03, rangeMm / 1000);
          const angleRad = THREE.MathUtils.degToRad(angleDeg);
          const dirX = Math.sin(angleRad);
          const dirZ = -Math.cos(angleRad);

          const endX = dirX * distM;
          const endZ = tofOriginZ + dirZ * distM;

          visual.beamMesh.visible = true;
          visual.beamMesh.scale.set(1, 1, distM);
          visual.beamMesh.position.set(dirX * (distM / 2), tofOriginY, tofOriginZ + dirZ * (distM / 2));
          visual.beamMesh.rotation.y = -angleRad;

          visual.wallMesh.visible = true;
          visual.wallMesh.position.set(endX, 0.08, endZ);
          visual.wallMesh.rotation.y = -angleRad;
          visual.wallMesh.scale.set(0.24 + distM * 0.16, 1, 1);

          const colorHex = distM < 0.35 ? '#ef4444' : distM < 0.8 ? '#f59e0b' : '#38bdf8';
          visual.beamMat.color.set(colorHex);
          visual.wallMat.color.set(colorHex);
          visual.wallMat.emissive.set(colorHex);
        });
      }

      renderer.render(scene, camera);
      animFrameId = window.requestAnimationFrame(renderLoop);
    };

    animFrameId = window.requestAnimationFrame(renderLoop);

    return () => {
      window.cancelAnimationFrame(animFrameId);
      resizeObserver.disconnect();
      host.removeEventListener('pointerdown', onPointerDown);
      host.removeEventListener('pointermove', onPointerMove);
      host.removeEventListener('pointerup', onPointerUp);
      host.removeEventListener('wheel', onWheel);

      ringGeometries.forEach((g) => g.dispose());
      ringMaterials.forEach((m) => m.dispose());
      axisGeo.dispose();
      axisMat.dispose();
      lowerDeckGeo.dispose();
      lowerDeckMat.dispose();
      upperDeckGeo.dispose();
      upperDeckMat.dispose();
      bumperGeo.dispose();
      bumperMat.dispose();
      lightPodGeo.dispose();
      lightBarLeftMat.dispose();
      lightBarRightMat.dispose();
      wheelGeo.dispose();
      tireMat.dispose();
      spokeGeo.dispose();
      spokeMat.dispose();
      camBodyGeo.dispose();
      camBodyMat.dispose();
      lensGeo.dispose();
      lensMat.dispose();
      frustumGeo.dispose();
      frustumMat.dispose();
      frustumEdgesGeo.dispose();
      frustumEdgesMat.dispose();
      beamGeo.dispose();
      wallGeo.dispose();
      tofVisuals.forEach((v) => {
        v.beamMat.dispose();
        v.wallMat.dispose();
      });
      outlawBodyGeo.dispose();
      outlawBodyMat.dispose();
      markerGeo.dispose();
      markerMat.dispose();
      lockRingGeo.dispose();
      lockRingMat.dispose();

      renderer.dispose();
      if (renderer.domElement.parentNode === host) {
        host.removeChild(renderer.domElement);
      }
    };
  }, []);

  // Compute 2D bounding-box overlay percentages for optional camera preview (640x480 frame)
  const overlayRect = useMemo(() => {
    if (!activePacket || !activePacket.visible) return null;
    const errX = activePacket.err_x ?? (activePacket.ex_norm !== null ? activePacket.ex_norm * 320 : 0);
    const cx = Math.max(0, Math.min(640, 320 + errX));
    const widthPx = Math.max(24, Math.min(580, activePacket.w ?? 120));
    const heightPx = Math.min(420, widthPx * 0.72);
    return {
      leftPct: (cx / 640) * 100,
      widthPct: (widthPx / 640) * 100,
      heightPct: (heightPx / 480) * 100,
    };
  }, [activePacket]);

  const formatTof = (val: number | null | undefined) =>
    val === null || val === undefined ? 'null (>2m)' : `${Math.round(val)}mm`;

  return (
    <div className="panel-card twin-panel">
      <div className="twin-header">
        <h3>PNL-01: 3D Digital Twin &amp; MJPEG Preview</h3>
        <div className="twin-controls">
          <button
            className={`twin-btn ${viewPreset === 'CHASE' ? 'active' : ''}`}
            onClick={() => applyCameraPreset('CHASE')}
          >
            3D Chase
          </button>
          <button
            className={`twin-btn ${viewPreset === 'TOP' ? 'active' : ''}`}
            onClick={() => applyCameraPreset('TOP')}
          >
            Top-Down
          </button>
          <button
            className={`twin-btn ${viewPreset === 'SIDE' ? 'active' : ''}`}
            onClick={() => applyCameraPreset('SIDE')}
          >
            Side
          </button>
          <button
            className={`twin-btn ${showMjpeg ? 'active' : ''}`}
            onClick={() => {
              setShowMjpeg((prev) => !prev);
              setMjpegConnected(false);
            }}
            title="Toggle optional MJPEG-over-HTTP preview from Raspberry Pi"
          >
            {showMjpeg ? 'MJPEG: ON' : 'MJPEG: OFF'}
          </button>
          <button
            className={`twin-btn ${uiT2Active ? 'test-active' : ''}`}
            onClick={() => setUiT2Active((prev) => !prev)}
            title="UI-T2 Verification Preset: pan_deg=-25, dist=1.2m, tof=[400,250,null]"
          >
            {uiT2Active ? 'UI-T2 Active' : 'UI-T2 Test'}
          </button>
        </div>
      </div>

      <div className="twin-body">
        <div className="twin-viewport-wrap">
          <div ref={containerRef} className="twin-canvas-host" />
          {webglError && (
             <div
               style={{
                 position: 'absolute',
                 inset: 0,
                 display: 'flex',
                 flexDirection: 'column',
                 alignItems: 'center',
                 justifyContent: 'center',
                 padding: '1rem',
                 textAlign: 'center',
                 color: '#94a3b8',
                 fontSize: '0.8rem',
                 gap: '0.4rem',
               }}
             >
               <strong style={{ color: '#f87171' }}>3D WebGL Bağlamı Oluşturulamadı</strong>
               <span>{webglError}</span>
               <span>VirtualBox Display ayarlarından Enable 3D Acceleration seçeneğini açın.</span>
             </div>
           )}
          <div className="twin-hud-top">
            <div className="twin-hud-pills">
              <span className="twin-pill">PHASE: {activePacket?.phase ?? 'N/A'}</span>
              <span
                className={`twin-pill ${
                  activePacket?.det_source === 'YOLO'
                    ? 'yolo'
                    : activePacket?.det_source === 'KALMAN'
                    ? 'kalman'
                    : 'lost'
                }`}
              >
                SRC: {activePacket?.det_source ?? 'LOST / NULL'}
              </span>
              {servoOverrideActive && <span className="twin-pill kalman">SERVO OVERRIDE</span>}
              {activePacket?.wd === 1 && <span className="twin-pill lost">HW WATCHDOG!</span>}
            </div>
            <span className="twin-pill">LOCAL FRAME (m)</span>
          </div>

          {activePacket?.phase === 'NOTIFY' && (
            <div className="twin-captured-banner">OUTLAW CAPTURED</div>
          )}

          <div className="twin-hud-bottom">
            <div className="twin-telemetry-box">
              <div>
                <strong>PAN:</strong> {activePacket ? `${activePacket.pan_deg.toFixed(1)}°` : 'N/A'} |{' '}
                <strong>OUTLAW:</strong>{' '}
                {activePacket?.visible && activePacket.target_dist_m !== null
                  ? `${activePacket.target_dist_m.toFixed(2)} m`
                  : 'HIDDEN (null)'}
              </div>
              <div>
                <strong>ToF [L, C, R]:</strong> [{formatTof(activePacket?.tof[0])},{' '}
                {formatTof(activePacket?.tof[1])}, {formatTof(activePacket?.tof[2])}]
              </div>
            </div>

            <div className="twin-telemetry-box">
              <div>
                <strong>FL:</strong> {(activePacket?.motors_m4[0] ?? 0).toFixed(2)} |{' '}
                <strong>FR:</strong> {(activePacket?.motors_m4[2] ?? 0).toFixed(2)} m/s
              </div>
              <div>
                <strong>BL:</strong> {(activePacket?.motors_m4[1] ?? 0).toFixed(2)} |{' '}
                <strong>BR:</strong> {(activePacket?.motors_m4[3] ?? 0).toFixed(2)} m/s
              </div>
            </div>
          </div>
        </div>

        {showMjpeg && (
          <div className="twin-mjpeg-pane">
            <div className="twin-mjpeg-url-row">
              <input
                type="text"
                value={mjpegUrl}
                onChange={(e) => {
                  setMjpegUrl(e.target.value);
                  setMjpegConnected(false);
                }}
                placeholder="http://sheriff.local:8000/video_feed"
              />
            </div>

            <div className="twin-mjpeg-frame">
              <img
                src={mjpegUrl}
                alt="SHERIFF MJPEG Stream"
                style={{ display: mjpegConnected ? 'block' : 'none' }}
                onLoad={() => setMjpegConnected(true)}
                onError={() => setMjpegConnected(false)}
              />

              {!mjpegConnected && (
                <div className="twin-mjpeg-fallback">
                  <span>640×480 CAM (HTTP OFFLINE)</span>
                  <div className="twin-reticle-crosshair" />
                  <span>
                    {activePacket?.visible
                      ? `w=${activePacket.w ?? '?'}px | conf=${
                          activePacket.conf?.toFixed(2) ?? 'N/A'
                        }`
                      : 'NO TARGET IN FRAME'}
                  </span>
                </div>
              )}

              {overlayRect && (
                <div
                  className={`twin-bbox-overlay ${
                    activePacket?.det_source === 'KALMAN' ? 'kalman' : ''
                  }`}
                  style={{
                    left: `${overlayRect.leftPct}%`,
                    width: `${overlayRect.widthPct}%`,
                    height: `${overlayRect.heightPct}%`,
                  }}
                >
                  <span className="twin-bbox-tag">
                    {activePacket?.det_source ?? 'DET'}{' '}
                    {activePacket?.conf !== null && activePacket?.conf !== undefined
                      ? `${Math.round(activePacket.conf * 100)}%`
                      : ''}
                  </span>
                </div>
              )}
            </div>
          </div>
        )}
      </div>
    </div>
  );
};
