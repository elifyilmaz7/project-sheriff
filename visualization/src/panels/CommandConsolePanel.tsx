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
    idle: '#9ca3af',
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
      <p className="panel-subhint">
        Mission execution commands, controller gains (Kp, Ki, Kd), and manual gimbal override.
      </p>

      {/* Mission Action Buttons */}
      <div className="cmd-action-row">
        <button
          type="button"
          className="cmd-btn-start"
          onClick={() => sendCommand({ type: 'COMMAND', action: 'START_MISSION' })}
        >
          START MISSION
        </button>
        <button
          type="button"
          className="cmd-btn-stop"
          onClick={() => sendCommand({ type: 'COMMAND', action: 'STOP' })}
        >
          STOP
        </button>
      </div>

      {/* ACK Status Banner */}
      <div className="cmd-ack-bar" data-testid="ack-status-banner">
        <span style={{ color: '#9ca3af' }}>COMMAND ACK:</span>
        <strong style={{ color: ackColorMap[ackDisplay.tone] }}>{ackDisplay.label}</strong>
      </div>

      {/* TUNE_PARAMS Form */}
      <form
        onSubmit={handleSendTuning}
        style={{ display: 'flex', flexDirection: 'column', gap: '0.45rem', marginBottom: '0.65rem' }}
      >
        <div className="cmd-grid-2">
          <label className="cmd-field">
            <span>Vmax (m/s) [{TUNING_LIMITS.vmax.min}–{TUNING_LIMITS.vmax.max}]</span>
            <input
              className="cmd-input"
              type="number"
              step={TUNING_LIMITS.vmax.step}
              min={TUNING_LIMITS.vmax.min}
              max={TUNING_LIMITS.vmax.max}
              value={vmax}
              onChange={(e) => setVmax(Number(e.target.value))}
            />
          </label>

          <label className="cmd-field">
            <span>Target Width w_ref (px) [{TUNING_LIMITS.w_ref.min}–{TUNING_LIMITS.w_ref.max}]</span>
            <input
              className="cmd-input"
              type="number"
              step={TUNING_LIMITS.w_ref.step}
              min={TUNING_LIMITS.w_ref.min}
              max={TUNING_LIMITS.w_ref.max}
              value={wRef}
              onChange={(e) => setWRef(Number(e.target.value))}
            />
          </label>

          <label className="cmd-field">
            <span>Capture Dist (m) [{TUNING_LIMITS.capture_dist_m.min}–{TUNING_LIMITS.capture_dist_m.max}]</span>
            <input
              className="cmd-input"
              type="number"
              step={TUNING_LIMITS.capture_dist_m.step}
              min={TUNING_LIMITS.capture_dist_m.min}
              max={TUNING_LIMITS.capture_dist_m.max}
              value={captureDistM}
              onChange={(e) => setCaptureDistM(Number(e.target.value))}
            />
          </label>

          <label className="cmd-field">
            <span>Capture Time (s, int) [{TUNING_LIMITS.capture_time_s.min}–{TUNING_LIMITS.capture_time_s.max}]</span>
            <input
              className="cmd-input"
              aria-label="Capture Time (s)"
              type="number"
              step={1}
              min={TUNING_LIMITS.capture_time_s.min}
              max={TUNING_LIMITS.capture_time_s.max}
              value={captureTimeS}
              onChange={(e) => handleCaptureTimeChange(e.target.value)}
              onBlur={() => setCaptureTimeS((prev) => Math.round(Number(prev) || 1))}
            />
          </label>
        </div>

        {(
          [
            ['Servo PID', servoPid, setServoPid],
            ['Steer PID', steerPid, setSteerPid],
            ['Speed PID', speedPid, setSpeedPid],
          ] as const
        ).map(([label, values, setter]) => (
          <div key={label} className="cmd-pid-row">
            <span>{label}</span>
            {([0, 1, 2] as const).map((idx) => (
              <input
                key={idx}
                className="cmd-input"
                type="number"
                step={TUNING_LIMITS.pid.step}
                min={TUNING_LIMITS.pid.min}
                max={TUNING_LIMITS.pid.max}
                value={values[idx]}
                onChange={(e) => updatePidTriplet(setter, idx, e.target.value)}
              />
            ))}
          </div>
        ))}

        <button type="submit" className="cmd-submit-btn">
          Send Tuning
        </button>
      </form>

      {/* Servo Override */}
      <div className="cmd-override-box">
        <label
          style={{
            display: 'flex',
            alignItems: 'center',
            gap: '0.45rem',
            fontSize: '0.72rem',
            color: '#e5e7eb',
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
        <pre className="cmd-json-preview">{JSON.stringify(lastSentCmd)}</pre>
      )}
    </div>
  );
};