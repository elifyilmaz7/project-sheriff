import React from 'react';
import { TelemetryProvider, useTelemetry } from './core/TelemetryProvider';
import { DigitalTwinPanel } from './panels/DigitalTwinPanel';
import { TelemetryChartsPanel } from './panels/TelemetryChartsPanel';
import { CommandConsolePanel } from './panels/CommandConsolePanel';
import { EventTimelinePanel } from './panels/EventTimelinePanel';
import './App.css';

const MissionDashboard: React.FC = () => {
  const { mode, setMode, linkStatus, latest, sendCommand, simulateLinkCut } = useTelemetry();

  return (
    <div className="app-shell">
      <header className="top-bar">
        <div className="brand">SHERIFF // MOD-UI Ground Station</div>
        <div className="controls">
          <span className={`badge ${linkStatus === 'LINK_LOST' ? 'danger' : 'ok'}`}>{linkStatus}</span>
          <span className="badge phase">{latest?.phase ?? 'IDLE'}</span>
          <button onClick={() => setMode(mode === 'MOCK' ? 'LIVE' : 'MOCK')}>
            Mode: {mode}
          </button>
          {mode === 'MOCK' && (
            <button onClick={simulateLinkCut}>Simulate Link Cut (10s)</button>
          )}
          <button
            className="stop-btn"
            onClick={() => sendCommand({ type: 'COMMAND', action: 'STOP' })}
          >
            STOP
          </button>
        </div>
      </header>

      <main className="grid-layout">
        <DigitalTwinPanel />
        <TelemetryChartsPanel />
        <CommandConsolePanel />
        <EventTimelinePanel />
      </main>
    </div>
  );
};

export default function App() {
  return (
    <TelemetryProvider>
      <MissionDashboard />
    </TelemetryProvider>
  );
}