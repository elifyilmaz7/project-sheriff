import React, { useState } from 'react';
import { useTelemetry } from '../core/TelemetryProvider';
import { formatAckStatus, TUNING_LIMITS } from '../core/validation';

export const CommandConsolePanel: React.FC = () => {
  const { sendCommand, lastSentCmd, lastAck } = useTelemetry();

  const [vmax, setVmax] = useState<number>(0.95);
  const [wRef, setWRef] = useState<number>(180);
  const [captureDistM, setCaptureDistM] = useState<number>(0.5);
  const [captureTimeS, setCaptureTimeS] = useState<number>(3);

  const [servoPid, setServoPid] = useState<[number, number, number]>([1.2, 0.05, 0.15]);
  const [steerPid, setSteerPid] = useState<[number, number, number]>([1.5, 0.0, 0.2]);
  const [speedPid, setSpeedPid] = useState<[number, number, number]>([1.0, 0.1, 0.05]);

  const [servoOverrideEn, setServoOverrideEn] = useState<boolean>(false);
  const [servoOverrideDeg, setServoOverrideDeg] = useState<number>(0);

  const handleCaptureTimeChange = (rawValue: string) => {
    if (rawValue === '') {
      setCaptureTimeS(TUNING_LIMITS.capture_time_s.min);
      return;
    }
    const parsed = parseInt(rawValue, 10);
    if (!Number.isNaN(parsed)) {
      setCaptureTimeS(parsed);
    }
  };

  const handleSendTuning = (e: React.FormEvent) => {
    e.preventDefault();
    const intCaptureTime = Math.round(Number(captureTimeS));
    setCaptureTimeS(intCaptureTime);

    sendCommand({
      type: 'TUNE_PARAMS',
      vmax: Number(vmax),
      w_ref: Number(wRef),
      capture_dist_m: Number(captureDistM),
      capture_time_s: intCaptureTime,
      servo_pid: servoPid,
      steer_pid: steerPid,
      speed_pid: speedPid,
    });
  };

  const handleServoOverride = (enabled: boolean, deg: number) => {
    setServoOverrideEn(enabled);
    setServoOverrideDeg(deg);
    sendCommand({
      type: 'SERVO_OVERRIDE',
      servo_override_en: enabled,
      servo_override_deg: Number(deg),
    });
  };

  const ackDisplay = formatAckStatus(lastAck);

  const ackColorMap = {
    idle: '#94a3b8',
    confirmed: '#34d399',
    pending: '#fbbf24',
    disconnected: '#f87171',
    rejected: '#f87171',
  } as const;

  const updatePidTriplet = (
    setter: React.Dispatch<React.SetStateAction<[number, number, number]>>,
    idx: 0 | 1 | 2,
    val: string
  ) => {
    const num = Number(val);
    setter((prev) => {
      const next: [number, number, number] = [...prev] as [number, number, number];
      next[idx] = Number.isFinite(num) ? num : 0;
      return next;
    });
  };

  return (
    <div className="panel-card">
      <h3>PNL-03 // Mission Commands &amp; PID Tuning</h3>

      {/* Mission Action Buttons */}
      <div style={{ display: 'flex', gap: '0.4rem', flexWrap: 'wrap', marginBottom: '0.65rem' }}>
        <button
          type="button"
          onClick={() => sendCommand({ type: 'COMMAND', action: 'START_MISSION' })}
          style={{
            backgroundColor: '#065f46',
            color: '#ecfdf5',
            border: '1px solid #10b981',
            borderRadius: '4px',
            padding: '0.32rem 0.6rem',
            fontSize: '0.73rem',
            fontWeight: 700,
            cursor: 'pointer',
          }}
        >
          START MISSION
        </button>
        <button
          type="button"
          onClick={() => sendCommand({ type: 'COMMAND', action: 'STOP' })}
          style={{
            backgroundColor: '#7f1d1d',
            color: '#fee2e2',
            border: '1px solid #ef4444',
            borderRadius: '4px',
            padding: '0.32rem 0.6rem',
            fontSize: '0.73rem',
            fontWeight: 800,
            cursor: 'pointer',
          }}
        >
          STOP
        </button>
      </div>

      {/* ACK Status Banner */}
      <div
        data-testid="ack-status-banner"
        style={{
          display: 'flex',
          justifyContent: 'space-between',
          alignItems: 'center',
          padding: '0.35rem 0.55rem',
          marginBottom: '0.65rem',
          borderRadius: '4px',
          backgroundColor: '#060910',
          border: '1px solid #1e293b',
          fontSize: '0.73rem',
          fontFamily: 'monospace',
        }}
      >
        <span style={{ color: '#64748b' }}>ACK STATUS:</span>
        <strong style={{ color: ackColorMap[ackDisplay.tone] }}>{ackDisplay.label}</strong>
      </div>

      {/* TUNE_PARAMS Form */}
      <form
        onSubmit={handleSendTuning}
        style={{ display: 'flex', flexDirection: 'column', gap: '0.45rem', marginBottom: '0.7rem' }}
      >
        <div style={{ display: 'grid', gridTemplateColumns: '1fr 1fr', gap: '0.45rem' }}>
          <label style={{ display: 'flex', flexDirection: 'column', fontSize: '0.7rem', color: '#94a3b8' }}>
            <span>Vmax (m/s) [{TUNING_LIMITS.vmax.min}–{TUNING_LIMITS.vmax.max}]</span>
            <input
              type="number"
              step={TUNING_LIMITS.vmax.step}
              min={TUNING_LIMITS.vmax.min}
              max={TUNING_LIMITS.vmax.max}
              value={vmax}
              onChange={(e) => setVmax(Number(e.target.value))}
              style={{
                background: '#060910',
                color: '#f1f5f9',
                border: '1px solid #334155',
                borderRadius: '4px',
                padding: '0.24rem 0.4rem',
                fontSize: '0.74rem',
              }}
            />
          </label>

          <label style={{ display: 'flex', flexDirection: 'column', fontSize: '0.7rem', color: '#94a3b8' }}>
            <span>Target Width w_ref (px) [{TUNING_LIMITS.w_ref.min}–{TUNING_LIMITS.w_ref.max}]</span>
            <input
              type="number"
              step={TUNING_LIMITS.w_ref.step}
              min={TUNING_LIMITS.w_ref.min}
              max={TUNING_LIMITS.w_ref.max}
              value={wRef}
              onChange={(e) => setWRef(Number(e.target.value))}
              style={{
                background: '#060910',
                color: '#f1f5f9',
                border: '1px solid #334155',
                borderRadius: '4px',
                padding: '0.24rem 0.4rem',
                fontSize: '0.74rem',
              }}
            />
          </label>

          <label style={{ display: 'flex', flexDirection: 'column', fontSize: '0.7rem', color: '#94a3b8' }}>
            <span>Capture Dist (m) [{TUNING_LIMITS.capture_dist_m.min}–{TUNING_LIMITS.capture_dist_m.max}]</span>
            <input
              type="number"
              step={TUNING_LIMITS.capture_dist_m.step}
              min={TUNING_LIMITS.capture_dist_m.min}
              max={TUNING_LIMITS.capture_dist_m.max}
              value={captureDistM}
              onChange={(e) => setCaptureDistM(Number(e.target.value))}
              style={{
                background: '#060910',
                color: '#f1f5f9',
                border: '1px solid #334155',
                borderRadius: '4px',
                padding: '0.24rem 0.4rem',
                fontSize: '0.74rem',
              }}
            />
          </label>

          <label style={{ display: 'flex', flexDirection: 'column', fontSize: '0.7rem', color: '#94a3b8' }}>
            <span>Capture Time (s, int) [{TUNING_LIMITS.capture_time_s.min}–{TUNING_LIMITS.capture_time_s.max}]</span>
            <input
              aria-label="Capture Time (s)"
              type="number"
              step={1}
              min={TUNING_LIMITS.capture_time_s.min}
              max={TUNING_LIMITS.capture_time_s.max}
              value={captureTimeS}
              onChange={(e) => handleCaptureTimeChange(e.target.value)}
              onBlur={() => setCaptureTimeS((prev) => Math.round(Number(prev) || 1))}
              style={{
                background: '#060910',
                color: '#f1f5f9',
                border: '1px solid #334155',
                borderRadius: '4px',
                padding: '0.24rem 0.4rem',
                fontSize: '0.74rem',
              }}
            />
          </label>
        </div>

        {/* PID Triplets */}
        {(
          [
            ['Servo PID', servoPid, setServoPid],
            ['Steer PID', steerPid, setSteerPid],
            ['Speed PID', speedPid, setSpeedPid],
          ] as const
        ).map(([label, values, setter]) => (
          <div
            key={label}
            style={{
              display: 'grid',
              gridTemplateColumns: '76px 1fr 1fr 1fr',
              gap: '0.35rem',
              alignItems: 'center',
              fontSize: '0.7rem',
              color: '#94a3b8',
            }}
          >
            <span>{label}</span>
            {([0, 1, 2] as const).map((idx) => (
              <input
                key={idx}
                type="number"
                step={TUNING_LIMITS.pid.step}
                min={TUNING_LIMITS.pid.min}
                max={TUNING_LIMITS.pid.max}
                value={values[idx]}
                onChange={(e) => updatePidTriplet(setter, idx, e.target.value)}
                style={{
                  width: '100%',
                  background: '#060910',
                  color: '#f1f5f9',
                  border: '1px solid #334155',
                  borderRadius: '4px',
                  padding: '0.2rem 0.35rem',
                  fontSize: '0.72rem',
                }}
              />
            ))}
          </div>
        ))}

        <button
          type="submit"
          style={{
            marginTop: '0.2rem',
            backgroundColor: '#1d4ed8',
            color: '#ffffff',
            border: '1px solid #3b82f6',
            borderRadius: '4px',
            padding: '0.35rem 0.65rem',
            fontSize: '0.74rem',
            fontWeight: 700,
            cursor: 'pointer',
          }}
        >
          Send Tuning
        </button>
      </form>

      {/* Servo Override */}
      <div
        style={{
          padding: '0.45rem 0.55rem',
          borderRadius: '4px',
          backgroundColor: '#060910',
          border: '1px solid #1e293b',
          display: 'flex',
          flexDirection: 'column',
          gap: '0.35rem',
        }}
      >
        <label
          style={{
            display: 'flex',
            alignItems: 'center',
            gap: '0.45rem',
            fontSize: '0.72rem',
            color: '#cbd5e1',
            cursor: 'pointer',
          }}
        >
          <input
            type="checkbox"
            checked={servoOverrideEn}
            onChange={(e) => handleServoOverride(e.target.checked, servoOverrideDeg)}
          />
          <span>Manual Servo Override ({servoOverrideDeg}°)</span>
        </label>
        <input
          type="range"
          min={TUNING_LIMITS.servo_override_deg.min}
          max={TUNING_LIMITS.servo_override_deg.max}
          step={1}
          value={servoOverrideDeg}
          disabled={!servoOverrideEn}
          onChange={(e) => handleServoOverride(servoOverrideEn, Number(e.target.value))}
        />
      </div>

      {lastSentCmd && (
        <pre style={{ marginTop: '0.55rem', marginBottom: 0 }}>
          {JSON.stringify(lastSentCmd)}
        </pre>
      )}
    </div>
  );
};