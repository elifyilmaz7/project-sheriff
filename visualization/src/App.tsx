import React, { useCallback, useEffect, useRef, useState } from 'react';
import { TelemetryProvider, useTelemetry } from './core/TelemetryProvider';
import { DigitalTwinPanel } from './panels/DigitalTwinPanel';
import { TelemetryChartsPanel } from './panels/TelemetryChartsPanel';
import { CommandConsolePanel } from './panels/CommandConsolePanel';
import { EventTimelinePanel } from './panels/EventTimelinePanel';
import './App.css';

type PanelId = 'twin' | 'charts' | 'console' | 'timeline';
type DragAxis = 'main-h' | 'right-v' | 'bottom-h';

const PANEL_META: { id: PanelId; code: string; label: string }[] = [
  { id: 'twin', code: 'PNL-01', label: '3D Twin' },
  { id: 'charts', code: 'PNL-02', label: 'Charts' },
  { id: 'console', code: 'PNL-03', label: 'Console' },
  { id: 'timeline', code: 'PNL-04', label: 'Timeline' },
];

const DEFAULT_VISIBILITY: Record<PanelId, boolean> = {
  twin: true,
  charts: true,
  console: true,
  timeline: true,
};

export const DashboardLayout: React.FC = () => {
  const {
    latest,
    linkStatus,
    linkMetrics,
    measuredHz,
    mode,
    setMode,
    wsUrl,
    setWsUrl,
    wsKey,
    setWsKey,
    reconnectWs,
    simulateDrop10s,
    isDroppingLink,
  } = useTelemetry();

  const [visiblePanels, setVisiblePanels] =
    useState<Record<PanelId, boolean>>(DEFAULT_VISIBILITY);
  const [maximizedPanel, setMaximizedPanel] = useState<PanelId | null>(null);

  const [leftWidthPct, setLeftWidthPct] = useState<number>(58);
  const [rightTopHeightPct, setRightTopHeightPct] = useState<number>(50);
  const [rightBottomLeftPct, setRightBottomLeftPct] = useState<number>(54);
  const [activeDrag, setActiveDrag] = useState<DragAxis | null>(null);

  const workspaceRef = useRef<HTMLDivElement | null>(null);
  const rightColRef = useRef<HTMLDivElement | null>(null);
  const bottomRowRef = useRef<HTMLDivElement | null>(null);

  const togglePanel = (id: PanelId) => {
    if (maximizedPanel === id) {
      setMaximizedPanel(null);
    }
    setVisiblePanels((prev) => {
      const next = { ...prev, [id]: !prev[id] };
      if (!Object.values(next).some(Boolean)) {
        return prev;
      }
      return next;
    });
  };

  const applyPreset = (preset: 'DEFAULT' | 'TWIN_FOCUS') => {
    setMaximizedPanel(null);
    setVisiblePanels(DEFAULT_VISIBILITY);
    if (preset === 'TWIN_FOCUS') {
      setLeftWidthPct(70);
      setRightTopHeightPct(45);
      setRightBottomLeftPct(55);
    } else {
      setLeftWidthPct(58);
      setRightTopHeightPct(50);
      setRightBottomLeftPct(54);
    }
  };

  const startDrag = useCallback((axis: DragAxis, e: React.PointerEvent) => {
    e.preventDefault();
    setActiveDrag(axis);
  }, []);

  useEffect(() => {
    if (!activeDrag) return;

    document.body.classList.add('is-resizing');

    const handlePointerMove = (e: PointerEvent) => {
      if (activeDrag === 'main-h' && workspaceRef.current) {
        const rect = workspaceRef.current.getBoundingClientRect();
        const pct = ((e.clientX - rect.left) / Math.max(1, rect.width)) * 100;
        setLeftWidthPct(Math.max(28, Math.min(80, pct)));
      } else if (activeDrag === 'right-v' && rightColRef.current) {
        const rect = rightColRef.current.getBoundingClientRect();
        const pct = ((e.clientY - rect.top) / Math.max(1, rect.height)) * 100;
        setRightTopHeightPct(Math.max(22, Math.min(78, pct)));
      } else if (activeDrag === 'bottom-h' && bottomRowRef.current) {
        const rect = bottomRowRef.current.getBoundingClientRect();
        const pct = ((e.clientX - rect.left) / Math.max(1, rect.width)) * 100;
        setRightBottomLeftPct(Math.max(25, Math.min(75, pct)));
      }
    };

    const handlePointerUp = () => {
      setActiveDrag(null);
      document.body.classList.remove('is-resizing');
    };

    window.addEventListener('pointermove', handlePointerMove);
    window.addEventListener('pointerup', handlePointerUp);

    return () => {
      document.body.classList.remove('is-resizing');
      window.removeEventListener('pointermove', handlePointerMove);
      window.removeEventListener('pointerup', handlePointerUp);
    };
  }, [activeDrag]);

  const renderWindowFrame = (id: PanelId, title: string, content: React.ReactNode) => {
    const isMax = maximizedPanel === id;
    return (
      <section className={`mc-window ${isMax ? 'is-maximized' : ''}`}>
        <div className="mc-window-chrome">
          <div className="mc-window-title">
            <span className="mc-window-dot" />
            <span>{title}</span>
          </div>
          <div className="mc-window-actions">
            <button
              className="mc-win-btn"
              onClick={() => setMaximizedPanel(isMax ? null : id)}
              title={isMax ? 'Restore Split View' : 'Maximize Panel'}
            >
              {isMax ? '⤡' : '⤢'}
            </button>
            <button
              className="mc-win-btn close"
              onClick={() => togglePanel(id)}
              title="Hide Panel (Re-open from Top Bar)"
            >
              ✕
            </button>
          </div>
        </div>
        <div className="mc-window-content">{content}</div>
      </section>
    );
  };

  const hasRightPanels =
    visiblePanels.charts || visiblePanels.console || visiblePanels.timeline;
  const hasBottomRightPanels = visiblePanels.console || visiblePanels.timeline;

  const batteryPct = latest
    ? Math.max(0, Math.min(100, Math.round(((latest.battery_v - 10.2) / (12.6 - 10.2)) * 100)))
    : 100;
  const lowBattery = latest !== null && latest.battery_v < 10.8;

  const formattedLoss =
    linkMetrics !== null
      ? `${(linkMetrics.loss_rate <= 1 ? linkMetrics.loss_rate * 100 : linkMetrics.loss_rate).toFixed(1)}%`
      : '--';
  const formattedRtt =
    linkMetrics !== null ? `${Math.round(linkMetrics.rtt_ms)} ms` : '-- ms';

  return (
    <div className="mc-shell">
      {/* MISSION CONTROL TITLE / TOP BAR */}
      <header className="mc-titlebar">
        <div className="mc-titlebar-section">
          <div className="mc-brand">
            <span className="mc-brand-emblem">◈</span>
            <div>
              <div className="mc-brand-name">SHERIFF // GCS</div>
              <div className="mc-brand-sub">AUTONOMOUS PURSUIT COMMAND</div>
            </div>
          </div>

          <div className="mc-divider" />

          {/* PANEL MANAGER TOGGLES */}
          <div className="mc-toolbar-group" title="Toggle Dashboard Panels">
            <span className="mc-group-label">PANELS</span>
            {PANEL_META.map((p) => {
              const active = visiblePanels[p.id];
              return (
                <button
                  key={p.id}
                  className={`mc-win-toggle ${active ? 'active' : ''}`}
                  onClick={() => togglePanel(p.id)}
                >
                  <span className="mc-toggle-led" />
                  <span>{p.label}</span>
                </button>
              );
            })}
          </div>

          <div className="mc-divider" />

          {/* LAYOUT PRESETS */}
          <div className="mc-toolbar-group">
            <span className="mc-group-label">LAYOUT</span>
            <button className="mc-ghost-btn" onClick={() => applyPreset('DEFAULT')}>
              Default
            </button>
            <button className="mc-ghost-btn" onClick={() => applyPreset('TWIN_FOCUS')}>
              Twin Focus
            </button>
          </div>
        </div>

        <div className="mc-titlebar-section">
          <div className="mc-mode-switch">
            <button
              className={mode === 'MOCK' ? 'active' : ''}
              onClick={() => setMode('MOCK')}
            >
              SIM 30Hz
            </button>
            <button
              className={mode === 'WS' ? 'active' : ''}
              onClick={() => setMode('WS')}
            >
              LIVE WS
            </button>
          </div>

          {mode === 'WS' && (
            <>
              <input
                className="mc-ws-input"
                type="text"
                aria-label="WebSocket URL"
                value={wsUrl}
                onChange={(e) => setWsUrl(e.target.value)}
                onKeyDown={(e) => e.key === 'Enter' && reconnectWs()}
                placeholder="ws://localhost:8000/ws/ui"
              />
              <input
                className="mc-ws-input"
                style={{ width: '115px' }}
                type="password"
                aria-label="Access Key"
                autoComplete="off"
                value={wsKey}
                onChange={(e) => setWsKey(e.target.value)}
                onKeyDown={(e) => e.key === 'Enter' && reconnectWs()}
                placeholder="Access Key"
                title="Sent as ?key=... query parameter (masked for projector safety)"
              />
              <button className="mc-ghost-btn" onClick={reconnectWs} title="Connect / Reconnect WS">
                Connect
              </button>
            </>
          )}

          <button
            className="mc-drop-btn"
            onClick={simulateDrop10s}
            disabled={isDroppingLink}
            title="UI-T4: Simulate 10s telemetry silence (LINK_LOST expected within 3s)"
          >
            {isDroppingLink ? 'DROPPING (10s)...' : 'TEST LINK DROP'}
          </button>

          {/* SERVER LINK METRICS (LOSS & RTT) */}
          <div
            className="mc-link-pill"
            style={{
              backgroundColor: 'rgba(15, 23, 42, 0.85)',
              color: '#94a3b8',
              border: '1px solid #334155',
            }}
            title="Server Link Telemetry (loss_rate & rtt_ms)"
          >
            <span>LOSS {formattedLoss}</span>
            <span>·</span>
            <span>{formattedRtt}</span>
          </div>

          <div className={`mc-link-pill status-${linkStatus.toLowerCase()}`}>
            <span className="mc-link-dot" />
            <span>{linkStatus}</span>
          </div>
        </div>
      </header>

      {/* MAIN RESIZABLE WORKSPACE */}
      <main className="mc-workspace" ref={workspaceRef}>
        {maximizedPanel ? (
          <div className="mc-single-pane">
            {maximizedPanel === 'twin' &&
              renderWindowFrame('twin', 'PNL-01 // 3D DIGITAL TWIN & OPTICAL VIEWPORT', <DigitalTwinPanel />)}
            {maximizedPanel === 'charts' &&
              renderWindowFrame(
                'charts',
                'PNL-02 // 5X REAL-TIME TELEMETRY',
                <TelemetryChartsPanel />
              )}
            {maximizedPanel === 'console' &&
              renderWindowFrame(
                'console',
                'PNL-03 // COMMAND & PID CONSOLE',
                <CommandConsolePanel />
              )}
            {maximizedPanel === 'timeline' &&
              renderWindowFrame(
                'timeline',
                'PNL-04 // FSM PHASE & EVENT LOG',
                <EventTimelinePanel />
              )}
          </div>
        ) : (
          <>
            {visiblePanels.twin && (
              <div
                className="mc-pane"
                style={{
                  width: hasRightPanels ? `${leftWidthPct}%` : '100%',
                }}
              >
                {renderWindowFrame(
                  'twin',
                  'PNL-01 // 3D DIGITAL TWIN & OPTICAL VIEWPORT',
                  <DigitalTwinPanel />
                )}
              </div>
            )}

            {visiblePanels.twin && hasRightPanels && (
              <div
                className={`mc-splitter vertical ${activeDrag === 'main-h' ? 'dragging' : ''}`}
                onPointerDown={(e) => startDrag('main-h', e)}
                title="Drag to resize Digital Twin vs Telemetry Dock"
              />
            )}

            {hasRightPanels && (
              <div
                className="mc-right-dock"
                ref={rightColRef}
                style={{
                  width: visiblePanels.twin ? `calc(${100 - leftWidthPct}% - 6px)` : '100%',
                }}
              >
                {visiblePanels.charts && (
                  <div
                    className="mc-pane"
                    style={{
                      height: hasBottomRightPanels ? `${rightTopHeightPct}%` : '100%',
                    }}
                  >
                    {renderWindowFrame(
                      'charts',
                      'PNL-02 // REAL-TIME CONTROL TELEMETRY',
                      <TelemetryChartsPanel />
                    )}
                  </div>
                )}

                {visiblePanels.charts && hasBottomRightPanels && (
                  <div
                    className={`mc-splitter horizontal ${
                      activeDrag === 'right-v' ? 'dragging' : ''
                    }`}
                    onPointerDown={(e) => startDrag('right-v', e)}
                    title="Drag to resize Charts vs Console/Timeline"
                  />
                )}

                {hasBottomRightPanels && (
                  <div
                    className="mc-bottom-row"
                    ref={bottomRowRef}
                    style={{
                      height: visiblePanels.charts
                        ? `calc(${100 - rightTopHeightPct}% - 6px)`
                        : '100%',
                    }}
                  >
                    {visiblePanels.console && (
                      <div
                        className="mc-pane"
                        style={{
                          width: visiblePanels.timeline ? `${rightBottomLeftPct}%` : '100%',
                        }}
                      >
                        {renderWindowFrame(
                          'console',
                          'PNL-03 // COMMAND & PID TUNING',
                          <CommandConsolePanel />
                        )}
                      </div>
                    )}

                    {visiblePanels.console && visiblePanels.timeline && (
                      <div
                        className={`mc-splitter vertical ${
                          activeDrag === 'bottom-h' ? 'dragging' : ''
                        }`}
                        onPointerDown={(e) => startDrag('bottom-h', e)}
                        title="Drag to resize Console vs Event Timeline"
                      />
                    )}

                    {visiblePanels.timeline && (
                      <div
                        className="mc-pane"
                        style={{
                          width: visiblePanels.console
                            ? `calc(${100 - rightBottomLeftPct}% - 6px)`
                            : '100%',
                        }}
                      >
                        {renderWindowFrame(
                          'timeline',
                          'PNL-04 // FSM STATE & EVENT LOG',
                          <EventTimelinePanel />
                        )}
                      </div>
                    )}
                  </div>
                )}
              </div>
            )}
          </>
        )}
      </main>

      {/* BOTTOM MISSION TELEMETRY STATUS BAR */}
      <footer className="mc-statusbar">
        <div className="mc-status-group">
          <span className="mc-stat">
            <span className="mc-stat-key">FSM PHASE:</span>
            <strong className={`mc-phase-tag phase-${(latest?.phase ?? 'PATROL').toLowerCase()}`}>
              {latest?.phase ?? 'STANDBY'}
            </strong>
          </span>
          <span className="mc-stat">
            <span className="mc-stat-key">MISSION T+:</span>
            <strong>{latest ? `${latest.t.toFixed(2)}s` : '0.00s'}</strong>
          </span>
          <span className="mc-stat">
            <span className="mc-stat-key">SEQ:</span>
            <strong>#{latest?.seq ?? 0}</strong>
          </span>
          <span className="mc-stat">
            <span className="mc-stat-key">SRC:</span>
            <strong>{latest?.source?.toUpperCase() ?? mode}</strong>
          </span>
        </div>

        <div className="mc-status-group">
          <span className={`mc-stat ${lowBattery ? 'warn' : ''}`}>
            <span className="mc-stat-key">3S LIPO:</span>
            <strong>
              {latest ? `${latest.battery_v.toFixed(2)}V (${batteryPct}%)` : '--.-V'}
            </strong>
          </span>
          <span className={`mc-stat ${latest?.wd === 1 ? 'danger' : 'ok'}`}>
            <span className="mc-stat-key">HW WD:</span>
            <strong>{latest?.wd === 1 ? 'TRIPPED (1)' : 'NOMINAL (0)'}</strong>
          </span>
          <span className="mc-stat" data-testid="measured-rate">
            <span className="mc-stat-key">RATE:</span>
            <strong>{measuredHz.toFixed(1)} Hz</strong>
          </span>
        </div>
      </footer>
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