import React, { useEffect, useRef, useState } from 'react';
import * as THREE from 'three';
import { OrbitControls } from 'three/examples/jsm/controls/OrbitControls.js';
import { GLTFLoader } from 'three/examples/jsm/loaders/GLTFLoader.js';
import { useTelemetry } from '../core/TelemetryProvider';

type CameraPreset = 'CHASE' | 'TOP' | 'FREE';

// Blender modeli +X (sağa) baktığı için +90° (Math.PI / 2) döndürerek ileri (-Z) hizalıyoruz
const SHERIFF_MODEL_YAW_OFFSET = Math.PI / 2;
const OUTLAW_MODEL_YAW_OFFSET = Math.PI / 2;

interface WheelBinding {
  obj: THREE.Object3D;
  localAxle: THREE.Vector3;
}

interface SheriffKinematics {
  wheelFL: WheelBinding | null;
  wheelBL: WheelBinding | null;
  wheelFR: WheelBinding | null;
  wheelBR: WheelBinding | null;
  turret: THREE.Object3D | null;
  redLights: THREE.Mesh[];
  blueLights: THREE.Mesh[];
}

function extractTofMm(pkt: Record<string, unknown>): [number, number, number] {
  const mmCandidate = pkt.tof_mm ?? pkt.tof ?? pkt.tof_distances;
  if (Array.isArray(mmCandidate) && mmCandidate.length >= 3) {
    return [
      Number(mmCandidate[0]) || 0,
      Number(mmCandidate[1]) || 0,
      Number(mmCandidate[2]) || 0,
    ];
  }
  const mCandidate = pkt.tof_m;
  if (Array.isArray(mCandidate) && mCandidate.length >= 3) {
    return [
      Math.round((Number(mCandidate[0]) || 0) * 1000),
      Math.round((Number(mCandidate[1]) || 0) * 1000),
      Math.round((Number(mCandidate[2]) || 0) * 1000),
    ];
  }
  return [1000, 1000, 1000];
}

function extractLockLabel(pkt: Record<string, unknown>): 'LOCKED' | 'KALMAN' | 'SEARCH' {
  if (typeof pkt.lock_state === 'string') {
    const upper = pkt.lock_state.toUpperCase();
    if (upper === 'LOCKED' || upper === 'KALMAN') return upper;
    return 'SEARCH';
  }
  if (pkt.locked === true || pkt.target_locked === true) return 'LOCKED';
  if (pkt.kalman === true || pkt.kalman_active === true) return 'KALMAN';
  return pkt.err_x !== null && pkt.err_x !== undefined ? 'LOCKED' : 'SEARCH';
}

function applyEmissiveMaterial(mesh: THREE.Mesh, hexColor: string): void {
  const mat = new THREE.MeshStandardMaterial({
    color: hexColor,
    emissive: hexColor,
    emissiveIntensity: 0.25,
    roughness: 0.35,
    metalness: 0.1,
  });
  mesh.material = mat;
}
function normalizeLoadedModel(
  root: THREE.Object3D,
  yawOffsetRad: number
): THREE.Group {
  const wrapper = new THREE.Group();
  root.rotation.y = yawOffsetRad;
  root.updateMatrixWorld(true);

  const initialBox = new THREE.Box3().setFromObject(root);
  const size = new THREE.Vector3();
  initialBox.getSize(size);
  const maxDim = Math.max(size.x, size.y, size.z);

  // Blender'dan milimetre (örn. 255 birim) çıktı alındıysa metreye (0.255 m) çevir
  if (maxDim > 2.0) {
    root.scale.multiplyScalar(0.001);
    root.updateMatrixWorld(true);
  }

  const scaledBox = new THREE.Box3().setFromObject(root);
  const center = new THREE.Vector3();
  scaledBox.getCenter(center);

  // Yatay merkezi (0,0)'a al, en alt noktayı y = 0 zeminine oturt
  root.position.x -= center.x;
  root.position.z -= center.z;
  root.position.y -= scaledBox.min.y;

  root.traverse((child) => {
    if ((child as THREE.Mesh).isMesh) {
      const mesh = child as THREE.Mesh;
      mesh.castShadow = true;
      mesh.receiveShadow = true;
    }
  });

  wrapper.add(root);
  wrapper.updateMatrixWorld(true);
  return wrapper;
}

function createWheelBinding(obj: THREE.Object3D): WheelBinding {
  obj.updateWorldMatrix(true, false);
  // Aracın dünya uzayındaki sağ-sol aks vektörünü (+X) tekerleğin kendi yerel eksenine dönüştür
  const p0 = obj.worldToLocal(new THREE.Vector3(0, 0, 0));
  const p1 = obj.worldToLocal(new THREE.Vector3(1, 0, 0));
  const localAxle = p1.sub(p0).normalize();
  return { obj, localAxle };
}

function bindSheriffKinematics(root: THREE.Object3D): SheriffKinematics {
  const kinematics: SheriffKinematics = {
    wheelFL: null,
    wheelBL: null,
    wheelFR: null,
    wheelBR: null,
    turret: null,
    redLights: [],
    blueLights: [],
  };

  root.traverse((obj) => {
    const name = obj.name.toLowerCase();

    if (name === 'wheel_fr_l') {
      kinematics.wheelFL = createWheelBinding(obj);
    } else if (name === 'wheel_ba_l') {
      kinematics.wheelBL = createWheelBinding(obj);
    } else if (name === 'wheel_fr_r') {
      kinematics.wheelFR = createWheelBinding(obj);
    } else if (name === 'wheel_ba_r') {
      kinematics.wheelBR = createWheelBinding(obj);
    } else if (!kinematics.turret && (name === 'camera' || name.includes('turret'))) {
      kinematics.turret = obj;
    }

    if ((obj as THREE.Mesh).isMesh) {
      const mesh = obj as THREE.Mesh;
      if (name.includes('light_red')) {
        applyEmissiveMaterial(mesh, '#ef4444');
        kinematics.redLights.push(mesh);
      } else if (name.includes('light_blue')) {
        applyEmissiveMaterial(mesh, '#3b82f6');
        kinematics.blueLights.push(mesh);
      }
    }
  });

  return kinematics;
}

export const DigitalTwinPanel: React.FC = () => {
  const { latest, linkStatus } = useTelemetry();
  const latestRef = useRef(latest);
  latestRef.current = latest;

  const linkStatusRef = useRef(linkStatus);
  linkStatusRef.current = linkStatus;

  const [cameraPreset, setCameraPreset] = useState<CameraPreset>('CHASE');
  const presetRef = useRef<CameraPreset>('CHASE');
  presetRef.current = cameraPreset;

  const [showMjpegOverlay, setShowMjpegOverlay] = useState<boolean>(false);
  const [mjpegUrl, setMjpegUrl] = useState<string>('http://localhost:8000/stream.mjpg');
  const [mjpegError, setMjpegError] = useState<boolean>(false);
  const [modelStatus, setModelStatus] = useState<{
    sheriff: 'LOADING' | 'GLB' | 'FALLBACK';
    outlaw: 'LOADING' | 'GLB' | 'FALLBACK';
  }>({ sheriff: 'LOADING', outlaw: 'LOADING' });

  const mountRef = useRef<HTMLDivElement | null>(null);
  const [webglUnavailable, setWebglUnavailable] = useState<boolean>(false);

  useEffect(() => {
    const container = mountRef.current;
    if (!container) return;

    let renderer: THREE.WebGLRenderer;
    try {
      renderer = new THREE.WebGLRenderer({ antialias: true, powerPreference: 'high-performance' });
    } catch {
      setWebglUnavailable(true);
      return;
    }

    const width = container.clientWidth || 640;
    const height = container.clientHeight || 420;
    renderer.setSize(width, height);
    renderer.setPixelRatio(Math.min(window.devicePixelRatio || 1, 2));
    renderer.shadowMap.enabled = true;
    renderer.shadowMap.type = THREE.PCFSoftShadowMap;
    renderer.toneMapping = THREE.ACESFilmicToneMapping;
    renderer.toneMappingExposure = 1.05;
    container.appendChild(renderer.domElement);

    const scene = new THREE.Scene();
    scene.background = new THREE.Color('#162238');
    scene.fog = new THREE.Fog('#162238', 4.5, 10.5);

    const camera = new THREE.PerspectiveCamera(48, width / height, 0.05, 50);
    camera.position.set(0, 1.05, 1.55);

    const controls = new OrbitControls(camera, renderer.domElement);
    controls.enableDamping = true;
    controls.dampingFactor = 0.08;
    controls.maxPolarAngle = Math.PI / 2 - 0.03;
    controls.minDistance = 0.35;
    controls.maxDistance = 9;
    controls.target.set(0, 0.12, -0.65);

    // Kullanıcı fareyle dünyayı tutup çevirdiğinde otomatik FREE moda geç
    const handleUserControlStart = () => {
      if (presetRef.current !== 'FREE') {
        presetRef.current = 'FREE';
        setCameraPreset('FREE');
      }
    };
    controls.addEventListener('start', handleUserControlStart);

    // Lighting (Açık zeminle uyumlu dengeli stüdyo ışığı)
    const hemiLight = new THREE.HemisphereLight('#e2edff', '#64748b', 1.15);
    scene.add(hemiLight);

    const dirLight = new THREE.DirectionalLight('#ffffff', 1.55);
    dirLight.position.set(2.2, 4.0, 2.4);
    dirLight.castShadow = true;
    dirLight.shadow.mapSize.width = 1024;
    dirLight.shadow.mapSize.height = 1024;
    dirLight.shadow.bias = -0.0005;
    scene.add(dirLight);

    const fillLight = new THREE.DirectionalLight('#93c5fd', 0.5);
    fillLight.position.set(-2.2, 1.8, -2.2);
    scene.add(fillLight);

    // Light Slate Studio Ground Plane (Gölge alan mat açık zemin)
    const groundGeo = new THREE.PlaneGeometry(18, 18);
    const groundMat = new THREE.MeshStandardMaterial({
      color: '#8b9cb5',
      roughness: 0.82,
      metalness: 0.06,
    });
    const groundMesh = new THREE.Mesh(groundGeo, groundMat);
    groundMesh.rotation.x = -Math.PI / 2;
    groundMesh.position.y = 0;
    groundMesh.receiveShadow = true;
    scene.add(groundMesh);

    // Arena Grid & Range Rings
    const grid = new THREE.GridHelper(12, 24, '#2b3e5e', '#667894');
    grid.position.y = 0.0015;
    scene.add(grid);

    const ringGeo = new THREE.RingGeometry(0.49, 0.51, 48);
    const ringMat = new THREE.MeshBasicMaterial({
      color: '#059669',
      side: THREE.DoubleSide,
      transparent: true,
      opacity: 0.65,
    });
    const captureRing = new THREE.Mesh(ringGeo, ringMat);
    captureRing.rotation.x = -Math.PI / 2;
    captureRing.position.y = 0.003;
    scene.add(captureRing);

    // ================= SHERIFF ROOT & FALLBACK =================
    const sheriffRoot = new THREE.Group();
    scene.add(sheriffRoot);

    const sheriffFallback = new THREE.Group();
    sheriffRoot.add(sheriffFallback);

    const chassisMat = new THREE.MeshStandardMaterial({
      color: '#18202c',
      metalness: 0.25,
      roughness: 0.62,
    });
    const chassis = new THREE.Mesh(new THREE.BoxGeometry(0.2, 0.07, 0.26), chassisMat);
    chassis.position.y = 0.075;
    chassis.castShadow = true;
    sheriffFallback.add(chassis);

    const wheelGeo = new THREE.CylinderGeometry(0.036, 0.036, 0.028, 20);
    wheelGeo.rotateZ(Math.PI / 2);
    const wheelMat = new THREE.MeshStandardMaterial({ color: '#111827', roughness: 0.8 });
    const wheelPositions: [number, number, number][] = [
      [-0.115, 0.036, -0.085],
      [0.115, 0.036, -0.085],
      [-0.115, 0.036, 0.085],
      [0.115, 0.036, 0.085],
    ];
    const fallbackWheels = wheelPositions.map(([x, y, z]) => {
      const w = new THREE.Mesh(wheelGeo, wheelMat);
      w.position.set(x, y, z);
      w.castShadow = true;
      sheriffFallback.add(w);
      return w;
    });

    const fallbackTurret = new THREE.Group();
    fallbackTurret.position.set(0, 0.125, -0.03);
    sheriffFallback.add(fallbackTurret);

    const cameraBody = new THREE.Mesh(
      new THREE.BoxGeometry(0.055, 0.035, 0.045),
      new THREE.MeshStandardMaterial({ color: '#38bdf8', metalness: 0.3, roughness: 0.4 })
    );
    fallbackTurret.add(cameraBody);

    const fbRedMat = new THREE.MeshStandardMaterial({
      color: '#ef4444',
      emissive: '#ef4444',
      emissiveIntensity: 0.2,
    });
    const fbBlueMat = new THREE.MeshStandardMaterial({
      color: '#3b82f6',
      emissive: '#3b82f6',
      emissiveIntensity: 0.2,
    });
    const redLightBar = new THREE.Mesh(new THREE.BoxGeometry(0.04, 0.018, 0.02), fbRedMat);
    redLightBar.position.set(-0.025, 0.118, 0.08);
    sheriffFallback.add(redLightBar);

    const blueLightBar = new THREE.Mesh(new THREE.BoxGeometry(0.04, 0.018, 0.02), fbBlueMat);
    blueLightBar.position.set(0.025, 0.118, 0.08);
    sheriffFallback.add(blueLightBar);

    // 60° FOV Sensor Cone (attached to turret pivot so it sweeps with pan_deg)
    const fovPivot = new THREE.Group();
    fovPivot.position.set(0, 0.13, -0.03);
    sheriffRoot.add(fovPivot);

    const fovLength = 1.6;
    const fovRadius = Math.tan(THREE.MathUtils.degToRad(30)) * fovLength;
    const fovGeo = new THREE.ConeGeometry(fovRadius, fovLength, 24, 1, true);
    fovGeo.translate(0, -fovLength / 2, 0);
    fovGeo.rotateX(Math.PI / 2);
    const fovMat = new THREE.MeshBasicMaterial({
      color: '#38bdf8',
      transparent: true,
      opacity: 0.12,
      side: THREE.DoubleSide,
      depthWrite: false,
    });
    const fovCone = new THREE.Mesh(fovGeo, fovMat);
    fovPivot.add(fovCone);

    // ToF Laser Rays + %50 Şeffaf Uç Engel Düzlemleri
    const makeTofRay = (angleRad: number) => {
      const mat = new THREE.LineBasicMaterial({ color: '#34d399' });
      const initialEndX = Math.sin(angleRad) * 1.2;
      const initialEndZ = -0.13 - Math.cos(angleRad) * 1.2;

      const geo = new THREE.BufferGeometry().setFromPoints([
        new THREE.Vector3(0, 0.075, -0.13),
        new THREE.Vector3(initialEndX, 0.075, initialEndZ),
      ]);
      const line = new THREE.Line(geo, mat);
      sheriffRoot.add(line);

      const planeGeo = new THREE.PlaneGeometry(0.11, 0.075);
      const planeMat = new THREE.MeshBasicMaterial({
        color: '#34d399',
        transparent: true,
        opacity: 0.5,
        side: THREE.DoubleSide,
        depthWrite: false,
      });
      const hitPlane = new THREE.Mesh(planeGeo, planeMat);
      hitPlane.position.set(initialEndX, 0.075, initialEndZ);
      hitPlane.rotation.y = -angleRad;

      const edgeGeo = new THREE.EdgesGeometry(planeGeo);
      const edgeMat = new THREE.LineBasicMaterial({
        color: '#34d399',
        transparent: true,
        opacity: 0.85,
      });
      hitPlane.add(new THREE.LineSegments(edgeGeo, edgeMat));
      sheriffRoot.add(hitPlane);

      return { line, geo, mat, hitPlane, planeGeo, planeMat, edgeGeo, edgeMat, angleRad };
    };
    const tofRays = [
      makeTofRay(THREE.MathUtils.degToRad(-24)),
      makeTofRay(0),
      makeTofRay(THREE.MathUtils.degToRad(24)),
    ];

    // ================= OUTLAW ROOT & FALLBACK =================
    const outlawRoot = new THREE.Group();
    outlawRoot.position.set(0, 0, -1.2);
    scene.add(outlawRoot);

    const outlawFallback = new THREE.Group();
    outlawRoot.add(outlawFallback);

    const outlawBody = new THREE.Mesh(
      new THREE.BoxGeometry(0.19, 0.075, 0.25),
      new THREE.MeshStandardMaterial({ color: '#f97316', metalness: 0.25, roughness: 0.55 })
    );
    outlawBody.position.y = 0.075;
    outlawBody.castShadow = true;
    outlawFallback.add(outlawBody);

    const targetRing = new THREE.Mesh(
      new THREE.RingGeometry(0.15, 0.175, 32),
      new THREE.MeshBasicMaterial({
        color: '#f59e0b',
        side: THREE.DoubleSide,
        transparent: true,
        opacity: 0.85,
      })
    );
    targetRing.rotation.x = -Math.PI / 2;
    targetRing.position.y = 0.004;
    outlawRoot.add(targetRing);

    // ================= LOAD BLENDER .GLB MODELS =================
    let disposed = false;
    let glbKinematics: SheriffKinematics | null = null;
    const loader = new GLTFLoader();

    loader.load(
      '/models/ui_sheriff.glb',
      (gltf) => {
        if (disposed) return;
        const normalized = normalizeLoadedModel(gltf.scene, SHERIFF_MODEL_YAW_OFFSET);
        sheriffRoot.add(normalized);
        sheriffRoot.updateMatrixWorld(true);
        glbKinematics = bindSheriffKinematics(normalized);

        if (glbKinematics.turret) {
          const turretWorldPos = new THREE.Vector3();
          glbKinematics.turret.getWorldPosition(turretWorldPos);
          const localPos = sheriffRoot.worldToLocal(turretWorldPos.clone());
          fovPivot.position.copy(localPos);
        }

        sheriffFallback.visible = false;
        setModelStatus((prev) => ({ ...prev, sheriff: 'GLB' }));
      },
      undefined,
      () => {
        if (!disposed) {
          setModelStatus((prev) => ({ ...prev, sheriff: 'FALLBACK' }));
        }
      }
    );

    loader.load(
      '/models/ui_outlaw.glb',
      (gltf) => {
        if (disposed) return;
        const normalized = normalizeLoadedModel(gltf.scene, OUTLAW_MODEL_YAW_OFFSET);
        outlawFallback.visible = false;
        outlawRoot.add(normalized);
        setModelStatus((prev) => ({ ...prev, outlaw: 'GLB' }));
      },
      undefined,
      () => {
        if (!disposed) {
          setModelStatus((prev) => ({ ...prev, outlaw: 'FALLBACK' }));
        }
      }
    );

    // ================= ANIMATION LOOP =================
    let animFrameId = 0;
    let lastFrameTime = performance.now();

    const animate = (now: number) => {
      animFrameId = requestAnimationFrame(animate);
      const dt = Math.min(0.1, (now - lastFrameTime) / 1000);
      lastFrameTime = now;

      const pkt = latestRef.current;
      const isLost = linkStatusRef.current === 'LINK_LOST';

      if (pkt) {
        const rawPkt = pkt as unknown as Record<string, unknown>;

        // 1. Wheel rotation: hesaplanan yerel aks vektörü etrafında döndür
        const [fl, bl, fr, br] = pkt.motors_m4;

        if (glbKinematics) {
          if (glbKinematics.wheelFL) {
            glbKinematics.wheelFL.obj.rotateOnAxis(glbKinematics.wheelFL.localAxle, -fl * dt * 8.0);
          }
          if (glbKinematics.wheelBL) {
            glbKinematics.wheelBL.obj.rotateOnAxis(glbKinematics.wheelBL.localAxle, -bl * dt * 8.0);
          }
          if (glbKinematics.wheelFR) {
            glbKinematics.wheelFR.obj.rotateOnAxis(glbKinematics.wheelFR.localAxle, -fr * dt * 8.0);
          }
          if (glbKinematics.wheelBR) {
            glbKinematics.wheelBR.obj.rotateOnAxis(glbKinematics.wheelBR.localAxle, -br * dt * 8.0);
          }
        } else {
          fallbackWheels[0].rotation.x -= fl * dt * 8.0;
          fallbackWheels[1].rotation.x -= fr * dt * 8.0;
          fallbackWheels[2].rotation.x -= bl * dt * 8.0;
          fallbackWheels[3].rotation.x -= br * dt * 8.0;
        }

        // 2. Camera turret pan & FOV cone
        const panRad = -THREE.MathUtils.degToRad(pkt.pan_deg);
        fovPivot.rotation.y = panRad;
        if (glbKinematics?.turret) {
          glbKinematics.turret.rotation.y = panRad;
        } else {
          fallbackTurret.rotation.y = panRad;
        }

        // 3. Red / Blue light bar strobe in NOTIFY phase
        const strobe = pkt.phase === 'NOTIFY' && Math.floor(now / 110) % 2 === 0;
        const redIntensity = pkt.phase === 'NOTIFY' ? (strobe ? 2.6 : 0.25) : 0.2;
        const blueIntensity = pkt.phase === 'NOTIFY' ? (!strobe ? 2.6 : 0.25) : 0.2;

        if (glbKinematics && (glbKinematics.redLights.length > 0 || glbKinematics.blueLights.length > 0)) {
          for (const m of glbKinematics.redLights) {
            (m.material as THREE.MeshStandardMaterial).emissiveIntensity = redIntensity;
          }
          for (const m of glbKinematics.blueLights) {
            (m.material as THREE.MeshStandardMaterial).emissiveIntensity = blueIntensity;
          }
        } else {
          fbRedMat.emissiveIntensity = redIntensity;
          fbBlueMat.emissiveIntensity = blueIntensity;
        }

        // 4. ToF laser rays & endpoint planes
        const tofValues = extractTofMm(rawPkt);
        tofValues.forEach((mm: number, i: number) => {
          const ray = tofRays[i];
          if (!ray) return;
          const distM = Math.max(0.05, Math.min(2.0, mm / 1000));
          const endX = Math.sin(ray.angleRad) * distM;
          const endZ = -0.13 - Math.cos(ray.angleRad) * distM;

          const posAttr = ray.geo.getAttribute('position') as THREE.BufferAttribute;
          posAttr.setXYZ(1, endX, 0.075, endZ);
          posAttr.needsUpdate = true;

          ray.hitPlane.position.set(endX, 0.075, endZ);

          const rayColor = mm < 250 ? '#ef4444' : mm < 450 ? '#f59e0b' : '#34d399';
          ray.mat.color.set(rayColor);
          ray.planeMat.color.set(rayColor);
          ray.edgeMat.color.set(rayColor);
        });

        // 5. Outlaw relative position
        const dist = pkt.target_dist_m ?? 1.25;
        const errX = pkt.err_x ?? 0;
        const bearingRad = THREE.MathUtils.degToRad(pkt.pan_deg + errX * 0.045);
        outlawRoot.position.x = Math.sin(bearingRad) * dist;
        outlawRoot.position.z = -Math.cos(bearingRad) * dist;
        outlawRoot.rotation.y = -bearingRad * 0.35;

        const currentLock = extractLockLabel(rawPkt);
        const targetColor = isLost
          ? '#ef4444'
          : currentLock === 'LOCKED'
          ? '#10b981'
          : currentLock === 'KALMAN'
          ? '#f59e0b'
          : '#64748b';
        (targetRing.material as THREE.MeshBasicMaterial).color.set(targetColor);
      }

      // Camera presets (yalnızca FREE değilken uygula; fareyle sürüklenince FREE olur)
      if (presetRef.current === 'CHASE') {
        camera.position.lerp(new THREE.Vector3(0, 1.05, 1.55), 0.1);
        controls.target.lerp(new THREE.Vector3(0, 0.12, -0.65), 0.1);
      } else if (presetRef.current === 'TOP') {
        camera.position.lerp(new THREE.Vector3(0, 2.55, 0.05), 0.1);
        controls.target.lerp(new THREE.Vector3(0, 0.05, -0.65), 0.1);
      }

      controls.update();
      renderer.render(scene, camera);
    };

    animFrameId = requestAnimationFrame(animate);

    renderer.domElement.style.display = 'block';

    const handleResize = () => {
      if (!container) return;
      const w = container.clientWidth;
      const h = container.clientHeight;
      if (w <= 0 || h <= 0) return;
      camera.aspect = w / h;
      camera.updateProjectionMatrix();
      renderer.setSize(w, h);
    };

    // Panel splitter sürüklendiğinde, preset değiştiğinde veya pencere boyutlandığında anında güncelle
    let resizeObserver: ResizeObserver | null = null;
    if (typeof ResizeObserver !== 'undefined') {
      resizeObserver = new ResizeObserver(() => {
        handleResize();
      });
      resizeObserver.observe(container);
    }
    window.addEventListener('resize', handleResize);
    handleResize();

    return () => {
      disposed = true;
      cancelAnimationFrame(animFrameId);
      resizeObserver?.disconnect();
      window.removeEventListener('resize', handleResize);
      controls.removeEventListener('start', handleUserControlStart);
      controls.dispose();
      for (const ray of tofRays) {
        ray.geo.dispose();
        ray.mat.dispose();
        ray.planeGeo.dispose();
        ray.planeMat.dispose();
        ray.edgeGeo.dispose();
        ray.edgeMat.dispose();
      }
      renderer.dispose();
      if (renderer.domElement.parentNode === container) {
        container.removeChild(renderer.domElement);
      }
    };
  }, []);

  const latestRaw = latest as unknown as Record<string, unknown> | null;
  const resolvedLockState = latestRaw ? extractLockLabel(latestRaw) : 'SEARCH';
  const resolvedTof = latestRaw ? extractTofMm(latestRaw) : null;

  const lockColor =
    linkStatus === 'LINK_LOST'
      ? '#f87171'
      : resolvedLockState === 'LOCKED'
      ? '#34d399'
      : resolvedLockState === 'KALMAN'
      ? '#fbbf24'
      : '#94a3b8';

  return (
    <div style={{ flex: 1, display: 'flex', flexDirection: 'column', minHeight: 0, position: 'relative' }}>
      {/* Top Viewport Toolbar */}
      <div
        className="twin-header"
        style={{
          display: 'flex',
          alignItems: 'center',
          justifyContent: 'space-between',
          gap: '0.5rem',
          padding: '0.38rem 0.65rem',
          flexWrap: 'wrap',
        }}
      >
        <div style={{ display: 'flex', alignItems: 'center', gap: '0.45rem', flexWrap: 'wrap' }}>
          <span
            className="twin-pill"
            style={{
              padding: '0.18rem 0.48rem',
              borderRadius: '4px',
              fontSize: '0.68rem',
              fontFamily: 'var(--font-mono)',
            }}
          >
            SHERIFF: <strong>{modelStatus.sheriff}</strong> · OUTLAW:{' '}
            <strong>{modelStatus.outlaw}</strong>
          </span>
        </div>

        <div style={{ display: 'flex', alignItems: 'center', gap: '0.35rem', flexWrap: 'wrap' }}>
          {(['CHASE', 'TOP', 'FREE'] as CameraPreset[]).map((preset) => (
            <button
              key={preset}
              type="button"
              className={`twin-btn ${cameraPreset === preset ? 'active' : ''}`}
              style={{
                padding: '0.2rem 0.5rem',
                borderRadius: '4px',
                fontSize: '0.69rem',
                fontWeight: 700,
                cursor: 'pointer',
              }}
              onClick={() => setCameraPreset(preset)}
            >
              {preset}
            </button>
          ))}
          <button
            type="button"
            className={`twin-btn ${showMjpegOverlay ? 'active' : ''}`}
            style={{
              padding: '0.2rem 0.5rem',
              borderRadius: '4px',
              fontSize: '0.69rem',
              fontWeight: 700,
              cursor: 'pointer',
            }}
            onClick={() => {
              setMjpegError(false);
              setShowMjpegOverlay((v) => !v);
            }}
          >
            MJPEG PIP
          </button>
        </div>
      </div>

      {/* 3D Canvas Container */}
      <div ref={mountRef} style={{ flex: 1, minHeight: '220px', position: 'relative', overflow: 'hidden' }}>
        {webglUnavailable && (
          <div
            style={{
              position: 'absolute',
              inset: 0,
              display: 'flex',
              alignItems: 'center',
              justifyContent: 'center',
              color: '#9fb0cf',
              fontSize: '0.78rem',
              padding: '1rem',
              textAlign: 'center',
            }}
          >
            3D WebGL context unavailable in headless/software environment — telemetry HUD active.
          </div>
        )}

        {/* Top-Left Lock & Range HUD */}
        <div
          className="twin-telemetry-box"
          style={{
            position: 'absolute',
            top: '10px',
            left: '10px',
            padding: '0.4rem 0.6rem',
            borderRadius: '6px',
            fontFamily: 'var(--font-mono)',
            fontSize: '0.7rem',
            display: 'flex',
            flexDirection: 'column',
            gap: '0.2rem',
            pointerEvents: 'none',
          }}
        >
          <div>
            LOCK:{' '}
            <strong style={{ color: lockColor }}>
              {linkStatus === 'LINK_LOST' ? 'LINK_LOST' : resolvedLockState}
            </strong>
          </div>
          <div>
            DIST:{' '}
            <strong>
              {latest?.target_dist_m !== null && latest?.target_dist_m !== undefined
                ? `${latest.target_dist_m.toFixed(2)} m`
                : '-- m'}
            </strong>
          </div>
          <div>
            PAN: <strong>{latest ? `${latest.pan_deg.toFixed(1)}°` : '0.0°'}</strong> · ERR:{' '}
            <strong>
              {latest?.err_x !== null && latest?.err_x !== undefined
                ? `${latest.err_x.toFixed(0)} px`
                : '-- px'}
            </strong>
          </div>
        </div>

        {/* Bottom-Left ToF & Wheel Telemetry HUD */}
        <div
          className="twin-telemetry-box"
          style={{
            position: 'absolute',
            bottom: '10px',
            left: '10px',
            padding: '0.38rem 0.6rem',
            borderRadius: '6px',
            fontFamily: 'var(--font-mono)',
            fontSize: '0.68rem',
            display: 'flex',
            gap: '0.75rem',
            flexWrap: 'wrap',
            pointerEvents: 'none',
          }}
        >
          <span>
            ToF [L/C/R]:{' '}
            <strong>
              {resolvedTof ? `${resolvedTof[0]}/${resolvedTof[1]}/${resolvedTof[2]} mm` : '--'}
            </strong>
          </span>
          <span>
            Motors:{' '}
            <strong>
              {latest
                ? latest.motors_m4.map((m) => m.toFixed(2)).join(', ')
                : '0.00, 0.00, 0.00, 0.00'}
            </strong>
          </span>
        </div>

        {/* Optional MJPEG PiP Overlay */}
        {showMjpegOverlay && (
          <div
            className="twin-telemetry-box"
            style={{
              position: 'absolute',
              top: '10px',
              right: '10px',
              width: '230px',
              padding: '0.4rem',
              borderRadius: '6px',
              display: 'flex',
              flexDirection: 'column',
              gap: '0.3rem',
            }}
          >
            <input
              className="mc-ws-input"
              style={{ width: '100%', fontSize: '0.66rem', padding: '0.2rem 0.35rem' }}
              value={mjpegUrl}
              onChange={(e) => {
                setMjpegError(false);
                setMjpegUrl(e.target.value);
              }}
              placeholder="http://localhost:8000/stream.mjpg"
            />
            {mjpegError ? (
              <div style={{ fontSize: '0.66rem', color: '#fca5a5', padding: '0.4rem 0' }}>
                MJPEG stream unreachable at {mjpegUrl}
              </div>
            ) : (
              <img
                src={mjpegUrl}
                alt="MJPEG Live Feed"
                style={{ width: '100%', borderRadius: '4px', display: 'block' }}
                onError={() => setMjpegError(true)}
              />
            )}
          </div>
        )}
      </div>
    </div>
  );
};