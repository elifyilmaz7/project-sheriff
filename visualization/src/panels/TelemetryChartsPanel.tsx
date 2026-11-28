import React from 'react';
import { useTelemetry } from '../core/TelemetryProvider';

export const TelemetryChartsPanel: React.FC = () => {
  const { history, latest } = useTelemetry();
  return (
    <div className="panel-card">
      <h3>PNL-02: 5x Live Telemetry Charts (N={history.length}/300)</h3>
      <p>Workstream 3 alanı (err_x, heading, dist, motors_m4, battery_v)</p>
      <pre>{JSON.stringify({ err_x: latest?.err_x, motors: latest?.motors_m4, bat: latest?.battery_v }, null, 2)}</pre>
    </div>
  );
};