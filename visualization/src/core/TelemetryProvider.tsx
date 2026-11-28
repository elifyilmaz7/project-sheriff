import React, { createContext, useContext, useEffect, useRef, useState } from 'react';
import type{
  AckPacket,
  MissionEventPacket,
  MissionPhase,
  OperatorOutputCommand,
  TelemetryInputPacket,
} from '../types/sheriff';

type ConnectionMode = 'MOCK' | 'LIVE';

interface TelemetryContextValue {
  mode: ConnectionMode;
  setMode: (m: ConnectionMode) => void;
  wsUrl: string;
  setWsUrl: (url: string) => void;
  linkStatus: 'CONNECTED' | 'LINK_LOST';
  latest: TelemetryInputPacket | null;
  history: TelemetryInputPacket[];
  events: MissionEventPacket[];
  lastAck: AckPacket | null;
  lastSentCmd: OperatorOutputCommand | null;
  sendCommand: (cmd: Omit<OperatorOutputCommand, 'cmd_id'>) => void;
  simulateLinkCut: () => void;
}

const TelemetryContext = createContext<TelemetryContextValue | null>(null);
const BUFFER_SIZE = 300; // 30 Hz * 10 sn rolling window

export const TelemetryProvider: React.FC<{ children: React.ReactNode }> = ({ children }) => {
  const [mode, setMode] = useState<ConnectionMode>('MOCK');
  const [wsUrl, setWsUrl] = useState('ws://localhost:8000/ws/ui');
  const [linkStatus, setLinkStatus] = useState<'CONNECTED' | 'LINK_LOST'>('CONNECTED');
  const [latest, setLatest] = useState<TelemetryInputPacket | null>(null);
  const [history, setHistory] = useState<TelemetryInputPacket[]>([]);
  const [events, setEvents] = useState<MissionEventPacket[]>([]);
  const [lastAck, setLastAck] = useState<AckPacket | null>(null);
  const [lastSentCmd, setLastSentCmd] = useState<OperatorOutputCommand | null>(null);

  const seqRef = useRef(0);
  const cmdIdRef = useRef(100);
  const lastRxTimeRef = useRef(Date.now());
  const linkCutUntilRef = useRef(0);
  const wsRef = useRef<WebSocket | null>(null);

  const pushTelemetry = (pkt: TelemetryInputPacket) => {
    lastRxTimeRef.current = Date.now();
    setLinkStatus('CONNECTED');
    setLatest(pkt);
    setHistory((prev) => {
      const next = [...prev, pkt];
      return next.length > BUFFER_SIZE ? next.slice(next.length - BUFFER_SIZE) : next;
    });
  };

  // 3.0 saniye veri gelmezse LINK_LOST işaretle (Bölüm 4.4.3 & 5.5)
  useEffect(() => {
    const watchdog = setInterval(() => {
      if (Date.now() - lastRxTimeRef.current > 3000) {
        setLinkStatus('LINK_LOST');
      }
    }, 250);
    return () => clearInterval(watchdog);
  }, []);

  // STANDALONE MOCK (30 Hz) veya LIVE WS akışı
  useEffect(() => {
    if (mode === 'MOCK') {
      const startTime = Date.now();
      const timer = setInterval(() => {
        if (Date.now() < linkCutUntilRef.current) return; // UI-T4 link cut simülasyonu

        seqRef.current += 1;
        const t = Number(((Date.now() - startTime) / 1000).toFixed(2));
        // Her 12 saniyede 1.5 saniyelik LOST (null) penceresi aç (UI-T1 testi)
        const cycle = t % 12;
        const isLost = cycle > 9.5 && cycle < 11.0;
        const phase: MissionPhase = isLost ? 'LOST' : 'PURSUIT';

        const pan = Number((25 * Math.sin(t * 1.4) * Math.exp(-0.05 * (t % 6))).toFixed(2));
        const errX = isLost ? null : Math.round(pan * 4.2);
        const vL = Number((0.75 + 0.15 * Math.sin(t * 2)).toFixed(2));
        const vR = Number((0.75 - 0.15 * Math.sin(t * 2)).toFixed(2));

        const packet: TelemetryInputPacket = {
          type: 'telemetry',
          source: 'sim',
          seq: seqRef.current,
          t,
          phase,
          visible: !isLost,
          det_source: isLost ? null : cycle > 8.5 ? 'KALMAN' : 'YOLO',
          err_x: errX,
          ex_norm: errX !== null ? Number((errX / 320).toFixed(3)) : null,
          w: isLost ? null : Math.round(140 + 30 * Math.sin(t)),
          conf: isLost ? null : 0.92,
          target_dist_m: isLost ? null : Number((1.3 + 0.3 * Math.cos(t * 0.8)).toFixed(2)),
          pan_deg: pan,
          heading_err_deg: Number((pan * 0.85).toFixed(2)),
          target_heading_deg: null,
          vl_ref: 0.8,
          vr_ref: 0.7,
          vl: vL,
          vr: vR,
          motors_m4: [vL, vL, vR, vR],
          tof: [1650, cycle > 5 && cycle < 7 ? 420 : 1850, null],
          battery_v: Number((11.8 - (t % 60) * 0.01).toFixed(2)),
          wd: 0,
          capture_count_s: 0,
        };

        pushTelemetry(packet);
      }, 33); // ~30 Hz

      return () => clearInterval(timer);
    } else {
      const ws = new WebSocket(wsUrl);
      wsRef.current = ws;
      ws.onmessage = (ev) => {
        const data = JSON.parse(ev.data);
        if (data.type === 'telemetry') pushTelemetry(data);
        else if (data.type === 'event') setEvents((prev) => [data, ...prev].slice(0, 200));
        else if (data.type === 'ack') setLastAck(data);
      };
      return () => ws.close();
    }
  }, [mode, wsUrl]);

  const sendCommand = (partialCmd: Omit<OperatorOutputCommand, 'cmd_id'>) => {
    cmdIdRef.current += 1;
    const fullCmd: OperatorOutputCommand = { cmd_id: cmdIdRef.current, ...partialCmd };
    setLastSentCmd(fullCmd);

    if (mode === 'LIVE' && wsRef.current?.readyState === WebSocket.OPEN) {
      wsRef.current.send(JSON.stringify(fullCmd));
      return;
    }

    // Standalone Mock ACK doğrulaması (Bölüm 4.8 & UI-T3)
    const outOfRange =
      (fullCmd.vmax !== undefined && fullCmd.vmax > 1.5) ||
      (fullCmd.servo_override_deg !== undefined && Math.abs(fullCmd.servo_override_deg) > 75);

    setTimeout(() => {
      setLastAck(
        outOfRange
          ? { type: 'ack', cmd_id: fullCmd.cmd_id, ok: false, reason: 'out_of_range' }
          : { type: 'ack', cmd_id: fullCmd.cmd_id, ok: true }
      );
    }, 40);
  };

  const simulateLinkCut = () => {
    linkCutUntilRef.current = Date.now() + 10000; // UI-T4: 10 sn kesinti
  };

  return (
    <TelemetryContext.Provider
      value={{
        mode,
        setMode,
        wsUrl,
        setWsUrl,
        linkStatus,
        latest,
        history,
        events,
        lastAck,
        lastSentCmd,
        sendCommand,
        simulateLinkCut,
      }}
    >
      {children}
    </TelemetryContext.Provider>
  );
};

export const useTelemetry = () => {
  const ctx = useContext(TelemetryContext);
  if (!ctx) throw new Error('useTelemetry must be used inside TelemetryProvider');
  return ctx;
};