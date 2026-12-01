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

  // 30 Hz Mock Engine
  useEffect(() => {
    if (mode !== 'MOCK') return;

    lastPacketTimeRef.current = Date.now();
    setLinkStatus('CONNECTED');

    const interval = window.setInterval(() => {
      if (Date.now() < dropUntilRef.current) {
        return; // Simulate packet blackout for UI-T4 testing
      }

      const seq = ++seqRef.current;
      const t = Number(((Date.now() - startTimeRef.current) / 1000).toFixed(3));

      // Change phase every ~3 seconds (90 ticks @ 30 Hz)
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

      const isLost = phase === 'LOST';
      const panDeg = manualServoRef.current.enabled
        ? manualServoRef.current.deg
        : Number((Math.sin(t * 1.4) * 38).toFixed(2));

      const baseSpeed =
        phase === 'PATROL'
          ? 0.45
          : phase === 'PURSUIT'
          ? 0.95
          : phase === 'APPROACH'
          ? 0.55
          : phase === 'ALIGN'
          ? 0.2
          : phase === 'DOCUMENT' || phase === 'NOTIFY'
          ? 0.0
          : 0.35;

      const steerDiff = isLost ? 0.12 : Number((Math.sin(t * 1.4) * 0.18).toFixed(3));
      const vlRef = Number((baseSpeed - steerDiff).toFixed(3));
      const vrRef = Number((baseSpeed + steerDiff).toFixed(3));
      const vl = Number((vlRef + Math.cos(t * 9) * 0.015).toFixed(3));
      const vr = Number((vrRef + Math.sin(t * 9) * 0.015).toFixed(3));

      const dist = isLost
        ? null
        : phase === 'APPROACH' || phase === 'ALIGN' || phase === 'DOCUMENT'
        ? Number((1.15 + Math.sin(t * 2) * 0.08).toFixed(2))
        : Number((2.6 + Math.cos(t * 0.7) * 0.9).toFixed(2));

      const errX = isLost ? null : Number((Math.sin(t * 1.4) * 95).toFixed(1));
      const exNorm = errX !== null ? Number((errX / 320).toFixed(3)) : null;

      const pkt: TelemetryInputPacket = {
        type: 'telemetry',
        source: 'sim',
        seq,
        t,
        phase,
        visible: !isLost,
        det_source: isLost ? null : phase === 'ACQUIRE' ? 'KALMAN' : 'YOLO',
        err_x: errX,
        ex_norm: exNorm,
        w: isLost ? null : Number((145 + Math.sin(t * 0.8) * 35).toFixed(1)),
        conf: isLost ? null : Number((0.86 + Math.cos(t * 1.2) * 0.09).toFixed(2)),
        target_dist_m: dist,
        pan_deg: panDeg,
        heading_err_deg: Number((Math.sin(t * 1.4) * 14).toFixed(2)),
        target_heading_deg: isLost ? null : Number(((t * 12) % 360).toFixed(1)),
        vl_ref: vlRef,
        vr_ref: vrRef,
        vl,
        vr,
        motors_m4: [
          vl,
          vr,
          Number((vl * 0.98).toFixed(3)),
          Number((vr * 1.02).toFixed(3)),
        ],
        tof: [
          dist !== null ? Number(Math.max(0.25, dist - 0.1).toFixed(2)) : 1.85,
          phase === 'PATROL' ? null : Number((1.4 + Math.sin(t) * 0.3).toFixed(2)),
          Number((1.55 + Math.cos(t) * 0.25).toFixed(2)),
        ],
        battery_v: Number(Math.max(11.1, 12.4 - (t % 600) * 0.0015).toFixed(2)),
        wd: 1,
        capture_count_s:
          phase === 'DOCUMENT' ? Number(((seq % 90) / 30).toFixed(2)) : phase === 'NOTIFY' ? 3.0 : 0,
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