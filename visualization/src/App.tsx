import React from 'react';
import { TelemetryProvider, useTelemetry } from './core/TelemetryProvider';
import { DigitalTwinPanel } from './panels/DigitalTwinPanel';
import { TelemetryChartsPanel } from './panels/TelemetryChartsPanel';
import { CommandConsolePanel } from './panels/CommandConsolePanel';
import { EventTimelinePanel } from './panels/EventTimelinePanel';
import './App.css';

const DashboardLayout: React.FC = () => {
  const {
    latest,
    linkStatus,
    mode,
    setMode,
    wsUrl,
    setWsUrl,
    simulateDrop10s,
    isDroppingLink,
  } = useTelemetry();

  return (
    <div className="app-shell">
      <header className="top-bar">
        <div className="top-bar-left">
          <span className="brand-title">SHERIFF // MOD-UI</span>
          <span className={`badge status-${linkStatus.toLowerCase()}`}>{linkStatus}</span>
          <span className="badge badge-neutral">
            SOURCE: {latest?.source?.toUpperCase() ?? mode}
          </span>
          <span className="badge badge-neutral">SEQ: {latest?.seq ?? 0}</span>
        </div>

        <div className="top-bar-right">
          <div className="mode-toggle">
            <button
              className={mode === 'MOCK' ? 'active' : ''}
              onClick={() => setMode('MOCK')}
            >
              Mock (30 Hz)
            </button>
            <button
              className={mode === 'WS' ? 'active' : ''}
              onClick={() => setMode('WS')}
            >
              WebSocket
            </button>
          </div>

          {mode === 'WS' && (
            <input
              className="ws-input"
              type="text"
              value={wsUrl}
              onChange={(e) => setWsUrl(e.target.value)}
              placeholder="ws://localhost:8765"
            />
          )}

          <button
            className="drop-btn"
            onClick={simulateDrop10s}
            disabled={isDroppingLink}
            title="UI-T4 Test: 10 sn paket akışını keser (3 sn içinde LINK_LOST beklenir)"
          >
            {isDroppingLink ? 'Simulating Drop (10s)...' : 'Test 10s Link Drop'}
          </button>
        </div>
      </header>

      <main className="dashboard-grid">
        <DigitalTwinPanel />
        <TelemetryChartsPanel />
        <CommandConsolePanel />
        <EventTimelinePanel />
      </main>
    </div>
  );
};

export function App() {
  return (
    <TelemetryProvider>
      <DashboardLayout />
    </TelemetryProvider>
  );
}

export default App;