import React from 'react';
import { useTelemetry } from '../core/TelemetryProvider';
import { TelemetryChart } from './TelemetryChart';

export const TelemetryChartsPanel: React.FC = () => {
  const { history } = useTelemetry();

  return (
    <div className="panel-card">
      <h3>PNL-02: Live Telemetry Charts (N={history.length}/300)</h3>

      <div className="telemetry-charts-grid">
        <TelemetryChart
          title="Error X"
          data={history.map(packet => packet.err_x)}
          color="#60a5fa"
          unit="px"
        />

        <TelemetryChart
          title="Heading Error"
          data={history.map(packet => packet.heading_err_deg)}
          color="#a78bfa"
          unit="deg"
        />

        <TelemetryChart
          title="Target Distance"
          data={history.map(packet => packet.target_dist_m)}
          color="#34d399"
          unit="m"
        />

        <TelemetryChart
          title="Motor M4"
          data={history.map(packet => packet.motors_m4[3])}
          color="#fbbf24"
        />

        <TelemetryChart
          title="Battery Voltage"
          data={history.map(packet => packet.battery_v)}
          color="#f87171"
          unit="V"
        />
      </div>
    </div>
  );
};