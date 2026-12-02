import { useEffect, useState } from 'react';
import { useTelemetry } from '../core/TelemetryProvider';

type Pid = [number, number, number];

const styles = `
.cc-btn {
  font-size: 15px;
  font-weight: 600;
  padding: 10px 14px;
  border-radius: 6px;
  border: 1px solid #2a3a5a;
  background: #1b2a4a;
  color: #e6f0ff;
  cursor: pointer;
  transition: transform 0.12s ease, filter 0.2s ease;
}
.cc-btn:hover { filter: brightness(1.2); }
.cc-btn:active { transform: scale(0.95); }
.cc-btn-stop {
  background: #c62828;
  border-color: #ff5a5a;
  color: #ffffff;
}
.cc-btn-send {
  background: #1f6feb;
  border-color: #58a6ff;
  color: #ffffff;
}
.cc-flash { animation: cc-pulse 0.45s ease-out; }
@keyframes cc-pulse {
  0% { box-shadow: 0 0 0 0 rgba(88, 166, 255, 0.9); }
  100% { box-shadow: 0 0 0 12px rgba(88, 166, 255, 0); }
}
.cc-input {
  width: 100%;
  box-sizing: border-box;
  padding: 6px 8px;
  font-size: 14px;
  border-radius: 4px;
  border: 1px solid #2a3a5a;
  background: #0b0f19;
  color: #e6f0ff;
}
.cc-section {
  margin-top: 14px;
  padding-top: 10px;
  border-top: 1px solid #2a3a5a;
}
.cc-section h4 {
  margin: 0 0 8px 0;
  color: #58a6ff;
  font-size: 15px;
}
.cc-label {
  display: block;
  margin-top: 8px;
  font-size: 14px;
  color: #c9d6ea;
}
`;

// One PID group: three sliders for Kp, Ki, Kd
function PidGroup({
  label,
  values,
  onChange,
}: {
  label: string;
  values: Pid;
  onChange: (v: Pid) => void;
}) {
  const names = ['Kp', 'Ki', 'Kd'];
  return (
    <div style={{ marginTop: 8 }}>
      <strong style={{ fontSize: 14, color: '#e6f0ff' }}>{label}</strong>
      {values.map((v, i) => (
        <label key={names[i]} className="cc-label">
          {names[i]}: <span style={{ color: '#58a6ff' }}>{v.toFixed(2)}</span>
          <input
            type="range"
            min={0}
            max={5}
            step={0.01}
            value={v}
            style={{ width: '100%', accentColor: '#1f6feb' }}
            onChange={(e) => {
              const next = [...values] as Pid;
              next[i] = Number(e.target.value);
              onChange(next);
            }}
          />
        </label>
      ))}
    </div>
  );
}

export function CommandConsolePanel() {
  const { sendCommand, lastSentCmd, lastAck } = useTelemetry();

  // Short visual "pulse" on the button that was just pressed
  const [flashKey, setFlashKey] = useState<string | null>(null);

  // Command ID that got no reply within 1.0 s
  const [timedOutId, setTimedOutId] = useState<number | null>(null);

  // Servo override state
  const [servoEn, setServoEn] = useState(false);
  const [servoDeg, setServoDeg] = useState(0);

  // PID state (starting values from the docs)
  const [servoPid, setServoPid] = useState<Pid>([1.2, 0.0, 0.1]);
  const [steerPid, setSteerPid] = useState<Pid>([3.2, 0.0, 0.2]);
  const [speedPid, setSpeedPid] = useState<Pid>([1.5, 0.1, 0.05]);
  const [vmax, setVmax] = useState(1.5);
  const [wRef, setWRef] = useState(396);
  const [captureDist, setCaptureDist] = useState(0.4);
  const [captureTime, setCaptureTime] = useState(3);

  const cmdId = lastSentCmd?.cmd_id;

  // Each time a new command is sent, start a 1-second "no reply" timer
  useEffect(() => {
    if (cmdId === undefined) return;
    const timer = setTimeout(() => setTimedOutId(cmdId), 1000);
    return () => clearTimeout(timer);
  }, [cmdId]);

  // Sends the command and runs the pulse animation
  function fire(key: string, cmd: Parameters<typeof sendCommand>[0]) {
    setFlashKey(key);
    setTimeout(() => setFlashKey(null), 450);
    sendCommand(cmd);
  }

  // Only use the ack if it belongs to the most recent command
  const ackMatches = !!lastAck && cmdId !== undefined && lastAck.cmd_id === cmdId;
  const confirmed = ackMatches && lastAck.ok;
  const rejected = ackMatches && !lastAck.ok;
  const notConfirmed = !ackMatches && cmdId !== undefined && timedOutId === cmdId;

  const flash = (key: string) => (flashKey === key ? 'cc-flash' : '');

  return (
    <div className="panel-card">
      <style>{styles}</style>

      <h3 style={{ color: '#58a6ff', fontSize: 17, margin: '0 0 6px 0' }}>
        PNL-03: Dynamic Command & PID Console
      </h3>

      {/* Mission controls */}
      <div style={{ display: 'flex', gap: 10, marginTop: 10 }}>
        <button
          className={`cc-btn cc-btn-send ${flash('start')}`}
          style={{ flex: 1 }}
          onClick={() => fire('start', { type: 'COMMAND', action: 'START_MISSION' })}
        >
          ▶ Start Mission
        </button>
        <button
          className={`cc-btn cc-btn-stop ${flash('stop')}`}
          style={{ flex: 1 }}
          onClick={() => fire('stop', { type: 'COMMAND', action: 'STOP' })}
        >
          ■ STOP
        </button>
      </div>

      {/* PID tuning */}
      <div className="cc-section">
        <h4>PID Tuning</h4>
        <PidGroup label="Camera Servo PID" values={servoPid} onChange={setServoPid} />
        <PidGroup label="Steering PID" values={steerPid} onChange={setSteerPid} />
        <PidGroup label="Speed PID" values={speedPid} onChange={setSpeedPid} />

        <label className="cc-label">
          vmax (m/s, max 1.5)
          <input
            className="cc-input"
            type="number"
            step={0.1}
            value={vmax}
            onChange={(e) => setVmax(Number(e.target.value))}
          />
        </label>
        <label className="cc-label">
          w_ref (px)
          <input
            className="cc-input"
            type="number"
            value={wRef}
            onChange={(e) => setWRef(Number(e.target.value))}
          />
        </label>
        <label className="cc-label">
          capture_dist_m
          <input
            className="cc-input"
            type="number"
            step={0.1}
            value={captureDist}
            onChange={(e) => setCaptureDist(Number(e.target.value))}
          />
        </label>
        <label className="cc-label">
          capture_time_s
          <input
            className="cc-input"
            type="number"
            value={captureTime}
            onChange={(e) => setCaptureTime(Number(e.target.value))}
          />
        </label>

        <button
          className={`cc-btn cc-btn-send ${flash('tune')}`}
          style={{ marginTop: 12, width: '100%' }}
          onClick={() =>
            fire('tune', {
              type: 'TUNE_PARAMS',
              servo_pid: servoPid,
              steer_pid: steerPid,
              speed_pid: speedPid,
              vmax,
              w_ref: wRef,
              capture_dist_m: captureDist,
              capture_time_s: captureTime,
            })
          }
        >
          Send Tuning
        </button>
      </div>

      {/* Servo override */}
      <div className="cc-section">
        <h4>Servo Override</h4>
        <label className="cc-label" style={{ display: 'flex', alignItems: 'center', gap: 6 }}>
          <input
            type="checkbox"
            checked={servoEn}
            onChange={(e) => setServoEn(e.target.checked)}
            style={{ width: 16, height: 16 }}
          />
          Enable override
        </label>
        <input
          type="range"
          min={-75}
          max={75}
          step={0.5}
          value={servoDeg}
          style={{ width: '100%', marginTop: 8, accentColor: '#1f6feb' }}
          onChange={(e) => setServoDeg(Number(e.target.value))}
        />
        <div style={{ textAlign: 'center', fontSize: 15, color: '#58a6ff' }}>{servoDeg}°</div>
        <button
          className={`cc-btn cc-btn-send ${flash('servo')}`}
          style={{ marginTop: 8, width: '100%' }}
          onClick={() =>
            fire('servo', {
              type: 'SERVO_OVERRIDE',
              servo_override_en: servoEn,
              servo_override_deg: servoDeg,
            })
          }
        >
          Send Override
        </button>
      </div>

      {/* Status */}
      <p
        style={{
          textAlign: 'center',
          fontSize: 16,
          fontWeight: 600,
          marginTop: 14,
          color: confirmed ? '#3fb950' : rejected || notConfirmed ? '#ff6b6b' : '#8b98b0',
        }}
      >
        {confirmed
          ? '✅ Confirmed'
          : rejected
          ? `❌ Rejected: ${lastAck.reason ?? 'unknown'}`
          : notConfirmed
          ? '⚠️ Not Confirmed (no reply in 1 s)'
          : 'Waiting for ACK...'}
      </p>

      {/* Packet inspector */}
      <div className="cc-section">
        <h4>Packet Inspector</h4>
        <pre
          style={{
            display: 'block',
            width: '100%',
            boxSizing: 'border-box',
            minHeight: 220,
            maxHeight: 360,
            overflow: 'auto',
            margin: 0,
            padding: 12,
            background: '#0b0f19',
            color: '#7CFC98',
            border: '1px solid #2a3a5a',
            borderRadius: 6,
            fontSize: 13,
            textAlign: 'center',
            whiteSpace: 'pre-wrap',
            wordBreak: 'break-all',
          }}
        >
          {JSON.stringify(lastSentCmd, null, 2)}
        </pre>
      </div>
    </div>
  );
}