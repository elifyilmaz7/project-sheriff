import React from 'react';
import { useTelemetry } from '../core/TelemetryProvider';

export const EventTimelinePanel: React.FC = () => {
  const { latest, linkStatus } = useTelemetry();
  return (
    <div className="panel-card">
      <h3>PNL-04: FSM Phase, Event Log & CSV Export</h3>
      <p>Phase: <strong>{latest?.phase ?? 'N/A'}</strong> | Source: {latest?.det_source ?? 'null'} | Link: {linkStatus}</p>
    </div>
  );
};