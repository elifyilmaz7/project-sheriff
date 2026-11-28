import React from 'react';
import { useTelemetry } from '../core/TelemetryProvider';

export const DigitalTwinPanel: React.FC = () => {
  const { latest } = useTelemetry();
  return (
    <div className="panel-card">
      <h3>PNL-01: 3D Digital Twin & MJPEG</h3>
      <p>Workstream 2 alanı (Three.js sahnesi buraya gelecek)</p>
      <pre>{JSON.stringify({ pan: latest?.pan_deg, dist: latest?.target_dist_m, tof: latest?.tof }, null, 2)}</pre>
    </div>
  );
};