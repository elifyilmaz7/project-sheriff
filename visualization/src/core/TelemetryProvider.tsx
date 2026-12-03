import React, {
  createContext,
  useCallback,
  useContext,
  useEffect,
  useRef,
  useState,
} from 'react';
import type {
  AckPacket,
  MissionEventPacket,
  MissionPhase,
  OperatorOutputCommand,
  TelemetryInputPacket,
} from '../types/sheriff';

export type DataSourceMode = 'MOCK' | 'WS';
export type LinkStatus = 'CONNECTED' | 'LINK_LOST' | 'DISCONNECTED';

interface TelemetryContextValue {
  latest: TelemetryInputPacket | null;
  history: TelemetryInputPacket[];
  events: MissionEventPacket[];
  linkStatus: LinkStatus;
  mode: DataSourceMode;
  setMode: (mode: DataSourceMode) => void;
  wsUrl: string;
  setWsUrl: (url: string) => void;
  sendCommand: (cmd: Omit<OperatorOutputCommand, 'cmd_id'>) => void;
  lastSentCmd: OperatorOutputCommand | null;
  lastAck: AckPacket | null;
  clearEvents: () => void;
  simulateDrop10s: () => void;
  isDroppingLink: boolean;
}

const TelemetryContext = createContext<TelemetryContextValue | undefined>(undefined);

const MAX_HISTORY = 300; // 10 seconds @ 30 Hz
const MAX_EVENTS = 200;
const WATCHDOG_TIMEOUT_MS = 3000;
const CAMERA_HALF_FOV_DEG = 30; // 60 deg horizontal FOV (Section 3.2.2)

const PHASE_SEQUENCE: MissionPhase[] = [
  'PATROL',
  'ACQUIRE',
  'PURSUIT',
  'LOST',
  'PURSUIT',
  'APPROACH',
  'ALIGN',
  'DOCUMENT',
  'NOTIFY',
];

function validateMockCommand(cmd: OperatorOutputCommand): AckPacket {
  if (cmd.type === 'TUNE_PARAMS') {
    if (cmd.vmax !== undefined && (cmd.vmax < 0.1 || cmd.vmax > 1.5)) {
      return { type: 'ack', cmd_id: cmd.cmd_id, ok: false, reason: 'out_of_range' };
    }
    if (cmd.w_ref !== undefined && (cmd.w_ref < 20 || cmd.w_ref > 400)) {
      return { type: 'ack', cmd_id: cmd.cmd_id, ok: false, reason: 'out_of_range' };
    }
    if (
      cmd.capture_dist_m !== undefined &&
      (cmd.capture_dist_m < 0.3 || cmd.capture_dist_m > 3.0)
    ) {
      return { type: 'ack', cmd_id: cmd.cmd_id, ok: false, reason: 'out_of_range' };
    }
    if (
      cmd.capture_time_s !== undefined &&
      (cmd.capture_time_s < 0.5 || cmd.capture_time_s > 15.0)
    ) {
      return { type: 'ack', cmd_id: cmd.cmd_id, ok: false, reason: 'out_of_range' };
    }
    const pidGroups = [cmd.servo_pid, cmd.steer_pid, cmd.speed_pid];
    for (const pid of pidGroups) {
      if (pid && pid.some((gain) => gain < 0 || gain > 20)) {
        return { type: 'ack', cmd_id: cmd.cmd_id, ok: false, reason: 'out_of_range' };
      }
    }
  }

  if (cmd.type === 'SERVO_OVERRIDE') {
    if (
      cmd.servo_override_deg !== undefined &&
      (cmd.servo_override_deg < -75 || cmd.servo_override_deg > 75)
    ) {
      return { type: 'ack', cmd_id: cmd.cmd_id, ok: false, reason: 'out_of_range' };
    }
  }

  return { type: 'ack', cmd_id: cmd.cmd_id, ok: true };
}

export const TelemetryProvider: React.FC<{ children: React.ReactNode }> = ({ children }) => {
  const [mode, setMode] = useState<DataSourceMode>('MOCK');
  const [wsUrl, setWsUrl] = useState<string>('ws://localhost:8765');
  const [latest, setLatest] = useState<TelemetryInputPacket | null>(null);
  const [history, setHistory] = useState<TelemetryInputPacket[]>([]);
  const [events, setEvents] = useState<MissionEventPacket[]>([]);
  const [linkStatus, setLinkStatus] = useState<LinkStatus>('CONNECTED');
  const [lastSentCmd, setLastSentCmd] = useState<OperatorOutputCommand | null>(null);
  const [lastAck, setLastAck] = useState<AckPacket | null>(null);
  const [isDroppingLink, setIsDroppingLink] = useState<boolean>(false);

  const seqRef = useRef<number>(0);
  const startTimeRef = useRef<number>(Date.now());
  const lastPacketTimeRef = useRef<number>(Date.now());
  const cmdIdRef = useRef<number>(1);
  const prevPhaseRef = useRef<MissionPhase>('PATROL');
  const wsRef = useRef<WebSocket | null>(null);
  const dropUntilRef = useRef<number>(0);
  const manualServoRef = useRef<{ enabled: boolean; deg: number }>({ enabled: false, deg: 0 });
  const currentPanRef = useRef<number>(0);

  const pushTelemetry = useCallback((pkt: TelemetryInputPacket) => {
    lastPacketTimeRef.current = Date.now();
    setLatest(pkt);
    setLinkStatus('CONNECTED');
    setHistory((prev) => {
      const next = prev.length >= MAX_HISTORY ? prev.slice(prev.length - MAX_HISTORY + 1) : prev;
      return [...next, pkt];
    });
  }, []);

  const pushEvent = useCallback((evt: MissionEventPacket) => {
    setEvents((prev) => {
      const next = prev.length >= MAX_EVENTS ? prev.slice(prev.length - MAX_EVENTS + 1) : prev;
      return [...next, evt];
    });
  }, []);

  const clearEvents = useCallback(() => {
    setEvents([]);
  }, []);

  const simulateDrop10s = useCallback(() => {
    dropUntilRef.current = Date.now() + 10000;
    setIsDroppingLink(true);
  }, []);

  // Watchdog timer: flags LINK_LOST if no packet arrives within 3 seconds
  useEffect(() => {
    const wdTimer = window.setInterval(() => {
      const now = Date.now();
      if (now >= dropUntilRef.current && isDroppingLink) {
        setIsDroppingLink(false);
      }

      if (mode === 'WS' && (!wsRef.current || wsRef.current.readyState !== WebSocket.OPEN)) {
        setLinkStatus('DISCONNECTED');
        return;
      }

      if (now - lastPacketTimeRef.current > WATCHDOG_TIMEOUT_MS) {
        setLinkStatus('LINK_LOST');
      }
    }, 250);

    return () => window.clearInterval(wdTimer);
  }, [mode, isDroppingLink]);

  // 30 Hz Kinematically Consistent Mock Engine
  useEffect(() => {
    if (mode !== 'MOCK') return;

    lastPacketTimeRef.current = Date.now();
    setLinkStatus('CONNECTED');

    const interval = window.setInterval(() => {
      if (Date.now() < dropUntilRef.current) {
        return;
      }

      const seq = ++seqRef.current;
      const t = Number(((Date.now() - startTimeRef.current) / 1000).toFixed(3));

      const phaseIdx = Math.floor(seq / 90) % PHASE_SEQUENCE.length;
      const phase = PHASE_SEQUENCE[phaseIdx];

      if (phase !== prevPhaseRef.current) {
        prevPhaseRef.current = phase;
        pushEvent({
          type: 'event',
          source: 'sim',
          seq,
          t,
          event: `PHASE_CHANGED_TO_${phase}`,
          phase,
        });
      }

      // 1. Independent OUTLAW world azimuth relative to SHERIFF chassis (-42 to +42 deg)
      const outlawAzimuthDeg = Math.sin(t * 0.52) * 30 + Math.cos(t * 0.21) * 12;

      // 2. 1D Camera Pan Servo behavior:
      // - Manual SERVO_OVERRIDE locks pan_deg directly
      // - PATROL / LOST sweeps search pattern
      // - Active tracking phases smoothly converge pan_deg toward outlawAzimuthDeg
      let desiredPan = 0;
      if (manualServoRef.current.enabled) {
        desiredPan = manualServoRef.current.deg;
      } else if (phase === 'PATROL' || phase === 'LOST') {
        desiredPan = Math.sin(t * 1.15) * 42;
      } else {
        desiredPan = outlawAzimuthDeg;
      }

      const trackingGain = manualServoRef.current.enabled ? 0.35 : 0.14;
      currentPanRef.current =
        currentPanRef.current + (desiredPan - currentPanRef.current) * trackingGain;
      const panDeg = Number(Math.max(-75, Math.min(75, currentPanRef.current)).toFixed(2));

      // 3. Relative optical angle error between target and camera centerline
      const opticalErrDeg = outlawAzimuthDeg - panDeg;
      const outOfCameraFov = Math.abs(opticalErrDeg) > CAMERA_HALF_FOV_DEG;
      const isTargetLost = phase === 'LOST' || phase === 'PATROL' || outOfCameraFov;

      const halfFovRad = (CAMERA_HALF_FOV_DEG * Math.PI) / 180;
      const errRad = (opticalErrDeg * Math.PI) / 180;
      const exNorm = isTargetLost
        ? null
        : Number(Math.max(-1, Math.min(1, Math.tan(errRad) / Math.tan(halfFovRad))).toFixed(3));
      const errX = exNorm !== null ? Number((exNorm * 320).toFixed(1)) : null;

      // 4. Chassis steering & wheel velocities
      const baseSpeed =
        phase === 'PATROL'
          ? 0.42
          : phase === 'PURSUIT'
          ? 0.95
          : phase === 'APPROACH'
          ? 0.55
          : phase === 'ALIGN'
          ? 0.22
          : phase === 'DOCUMENT' || phase === 'NOTIFY'
          ? 0.0
          : 0.38;

      const headingErrDeg = Number((panDeg * 0.85).toFixed(2));
      const steerDiff = Number(
        Math.max(-0.28, Math.min(0.28, (headingErrDeg / 75) * 0.28)).toFixed(3)
      );
      const vlRef = Number((baseSpeed + steerDiff).toFixed(3));
      const vrRef = Number((baseSpeed - steerDiff).toFixed(3));
      const vl = Number((vlRef + Math.cos(t * 9) * 0.012).toFixed(3));
      const vr = Number((vrRef + Math.sin(t * 9) * 0.012).toFixed(3));

      const dist = isTargetLost
        ? null
        : phase === 'APPROACH' || phase === 'ALIGN' || phase === 'DOCUMENT' || phase === 'NOTIFY'
        ? Number((0.42 + Math.sin(t * 1.5) * 0.06).toFixed(2))
        : Number((1.85 + Math.cos(t * 0.45) * 0.65).toFixed(2));

      const apparentW =
        dist !== null ? Number(Math.max(48, Math.min(390, 185 / dist)).toFixed(1)) : null;

      const pkt: TelemetryInputPacket = {
        type: 'telemetry',
        source: 'sim',
        seq,
        t,
        phase,
        visible: !isTargetLost,
        det_source: isTargetLost ? null : phase === 'ACQUIRE' ? 'KALMAN' : 'YOLO',
        err_x: errX,
        ex_norm: exNorm,
        w: apparentW,
        conf: isTargetLost ? null : Number((0.88 + Math.cos(t * 1.2) * 0.08).toFixed(2)),
        target_dist_m: dist,
        pan_deg: panDeg,
        heading_err_deg: headingErrDeg,
        target_heading_deg: isTargetLost ? null : Number((outlawAzimuthDeg * 1.1).toFixed(1)),
        vl_ref: vlRef,
        vr_ref: vrRef,
        vl,
        vr,
        motors_m4: [
          vl,
          Number((vl * 0.99).toFixed(3)),
          vr,
          Number((vr * 1.01).toFixed(3)),
        ],
        tof: [
          dist !== null ? Math.round(Math.max(250, (dist - 0.12) * 1000)) : 1850,
          phase === 'PATROL' ? null : Math.round(1450 + Math.sin(t * 0.8) * 280),
          Math.round(1600 + Math.cos(t * 0.7) * 240),
        ],
        battery_v: Number(Math.max(11.1, 12.4 - (t % 600) * 0.0015).toFixed(2)),
        wd: 0,
        capture_count_s:
          phase === 'DOCUMENT' ? Math.min(3, Math.floor((seq % 90) / 30) + 1) : phase === 'NOTIFY' ? 3 : 0,
      };

      pushTelemetry(pkt);
    }, 33); // ~30 Hz

    return () => window.clearInterval(interval);
  }, [mode, pushTelemetry, pushEvent]);

  // Live WebSocket Client Mode
  useEffect(() => {
    if (mode !== 'WS') {
      if (wsRef.current) {
        wsRef.current.close();
        wsRef.current = null;
      }
      return;
    }

    setLinkStatus('DISCONNECTED');
    const ws = new WebSocket(wsUrl);
    wsRef.current = ws;

    ws.onopen = () => {
      lastPacketTimeRef.current = Date.now();
      setLinkStatus('CONNECTED');
    };

    ws.onmessage = (event) => {
      if (Date.now() < dropUntilRef.current) return;
      try {
        const data = JSON.parse(String(event.data));
        if (data.type === 'telemetry') {
          pushTelemetry(data as TelemetryInputPacket);
        } else if (data.type === 'event') {
          pushEvent(data as MissionEventPacket);
        } else if (data.type === 'ack') {
          setLastAck(data as AckPacket);
        }
      } catch {
        // Ignore malformed packets
      }
    };

    ws.onerror = () => {
      setLinkStatus('DISCONNECTED');
    };

    ws.onclose = () => {
      setLinkStatus('DISCONNECTED');
    };

    return () => {
      ws.close();
    };
  }, [mode, wsUrl, pushTelemetry, pushEvent]);

  const sendCommand = useCallback(
    (partialCmd: Omit<OperatorOutputCommand, 'cmd_id'>) => {
      const cmd: OperatorOutputCommand = {
        ...partialCmd,
        cmd_id: cmdIdRef.current++,
      };
      setLastSentCmd(cmd);

      if (cmd.type === 'SERVO_OVERRIDE') {
        manualServoRef.current = {
          enabled: Boolean(cmd.servo_override_en),
          deg: cmd.servo_override_deg ?? 0,
        };
      }

      if (mode === 'WS' && wsRef.current && wsRef.current.readyState === WebSocket.OPEN) {
        wsRef.current.send(JSON.stringify(cmd));
      } else {
        const ack = validateMockCommand(cmd);
        window.setTimeout(() => {
          setLastAck(ack);
          if (cmd.type === 'COMMAND' && cmd.action) {
            pushEvent({
              type: 'event',
              source: 'sim',
              seq: seqRef.current,
              t: Number(((Date.now() - startTimeRef.current) / 1000).toFixed(3)),
              event: `OPERATOR_${cmd.action}`,
              phase: prevPhaseRef.current,
            });
          }
        }, 40);
      }
    },
    [mode, pushEvent]
  );

  return (
    <TelemetryContext.Provider
      value={{
        latest,
        history,
        events,
        linkStatus,
        mode,
        setMode,
        wsUrl,
        setWsUrl,
        sendCommand,
        lastSentCmd,
        lastAck,
        clearEvents,
        simulateDrop10s,
        isDroppingLink,
      }}
    >
      {children}
    </TelemetryContext.Provider>
  );
};

export const useTelemetry = (): TelemetryContextValue => {
  const ctx = useContext(TelemetryContext);
  if (!ctx) {
    throw new Error('useTelemetry must be used within a TelemetryProvider');
  }
  return ctx;
};