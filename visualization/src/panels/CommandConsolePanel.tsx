import React from 'react';
import { useTelemetry } from '../core/TelemetryProvider';

export const CommandConsolePanel: React.FC = () => {
  const { sendCommand, lastSentCmd, lastAck } = useTelemetry();
  return (
    <div className="panel-card">
      <h3>PNL-03: Dynamic Command & PID Console</h3>
      <p>Workstream 4 alanı (PID sliderları ve override buraya gelecek)</p>
      <button onClick={() => sendCommand({ type: 'COMMAND', action: 'START_MISSION' })}>START_MISSION</button>
      <button onClick={() => sendCommand({ type: 'TUNE_PARAMS', vmax: 1.8 })}>Test Out-of-Range (vmax=1.8)</button>
      <pre>Sent: {JSON.stringify(lastSentCmd)}</pre>
      <pre>ACK: {JSON.stringify(lastAck)}</pre>
    </div>
  );
};