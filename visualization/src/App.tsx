import React, { useCallback, useEffect, useRef, useState } from 'react';
import { TelemetryProvider, useTelemetry } from './core/TelemetryProvider';
import { DigitalTwinPanel } from './panels/DigitalTwinPanel';
import { TelemetryChartsPanel } from './panels/TelemetryChartsPanel';
import { CommandConsolePanel } from './panels/CommandConsolePanel';
import { EventTimelinePanel } from './panels/EventTimelinePanel';
import { DetachedPanelPortal } from './components/DetachedPanelPortal';
import './App.css';

type PanelId = 'twin' | 'charts' | 'console' | 'timeline';
type DragAxis = 'main-h' | 'right-v' | 'bottom-h';
type PanelRole = 'spatial' | 'telemetry' | 'control' | 'events';

const PANEL_CONFIG: Record<
  PanelId,
  { shortLabel: string; role: PanelRole; title: string; roleTag: string }
> = {
  twin: {
    shortLabel: '3D Twin',
    role: 'spatial',
    title: '3D Kinematic & Sensor View',
    roleTag: 'POSE · FOV · TOF',
  },
  charts: {
    shortLabel: 'Axis Plots',
    role: 'telemetry',
    title: 'Real-Time Telemetry Plots',
    roleTag: 'X/Y AXIS SIGNALS',
  },
  console: {
    shortLabel: 'Control & PID',
    role: 'control',
    title: 'Mission Commands & PID Tuning',
    roleTag: 'ACTUATOR & GAINS',
  },
  timeline: {
    shortLabel: 'Event Log',
    role: 'events',
    title: 'FSM State & Event Log',
    roleTag: 'PHASE HISTORY',
  },
};

const PANEL_ORDER: PanelId[] = ['twin', 'charts', 'console', 'timeline'];

const DEFAULT_VISIBILITY: Record<PanelId, boolean> = {
  twin: true,
  charts: true,
  console: true,
  timeline: true,
};

const DEFAULT_DETACHED: Record<PanelId, boolean> = {
  twin: false,
  charts: false,
  console: false,
  timeline: false,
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
  const [detachedPanels, setDetachedPanels] =
    useState<Record<PanelId, boolean>>(DEFAULT_DETACHED);
  const [maximizedPanel, setMaximizedPanel] = useState<PanelId | null>(null);

  const [leftWidthPct, setLeftWidthPct] = useState<number>(52);
  const [rightTopHeightPct, setRightTopHeightPct] = useState<number>(56);
  const [rightBottomLeftPct, setRightBottomLeftPct] = useState<number>(56);
  const [activeDrag, setActiveDrag] = useState<DragAxis | null>(null);

  const workspaceRef = useRef<HTMLDivElement | null>(null);
  const rightColRef = useRef<HTMLDivElement | null>(null);
  const bottomRowRef = useRef<HTMLDivElement | null>(null);

  const detachPanel = useCallback((id: PanelId) => {
    setMaximizedPanel((prev) => (prev === id ? null : prev));
    setVisiblePanels((prev) => ({ ...prev, [id]: true }));
    setDetachedPanels((prev) => ({ ...prev, [id]: true }));
  }, []);

  const redockPanel = useCallback((id: PanelId) => {
    setDetachedPanels((prev) => ({ ...prev, [id]: false }));
    setVisiblePanels((prev) => ({ ...prev, [id]: true }));
  }, []);

  const togglePanel = (id: PanelId) => {
    if (detachedPanels[id]) {
      redockPanel(id);
      return;
    }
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

  const applyPreset = (preset: 'DEFAULT' | 'PLOTS_FOCUS') => {
    setMaximizedPanel(null);
    setDetachedPanels(DEFAULT_DETACHED);
    setVisiblePanels(DEFAULT_VISIBILITY);
    if (preset === 'PLOTS_FOCUS') {
      setLeftWidthPct(40);
      setRightTopHeightPct(64);
      setRightBottomLeftPct(55);
    } else {
      setLeftWidthPct(52);
      setRightTopHeightPct(56);
      setRightBottomLeftPct(56);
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
        setLeftWidthPct(Math.max(28, Math.min(78, pct)));
      } else if (activeDrag === 'right-v' && rightColRef.current) {
        const rect = rightColRef.current.getBoundingClientRect();
        const pct = ((e.clientY - rect.top) / Math.max(1, rect.height)) * 100;
        setRightTopHeightPct(Math.max(25, Math.min(78, pct)));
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

  const renderPanelBody = (id: PanelId) => {
    switch (id) {
      case 'twin':
        return <DigitalTwinPanel />;
      case 'charts':
        return <TelemetryChartsPanel />;
      case 'console':
        return <CommandConsolePanel />;
      case 'timeline':
        return <EventTimelinePanel />;
    }
  };

  const renderWindowFrame = (id: PanelId) => {
    const cfg = PANEL_CONFIG[id];
    const isMax = maximizedPanel === id;
    return (
      <section className={`mc-window ${isMax ? 'is-maximized' : ''}`}>
        <div className="mc-window-chrome">
          <div className="mc-window-title">
            <span className={`mc-focus-bar role-${cfg.role}`} />
            <span className="mc-window-title-text">{cfg.title}</span>
            <span className="mc-window-role-tag">{cfg.roleTag}</span>
          </div>
          <div className="mc-window-actions">
            <button
              type="button"
              className="mc-win-btn"
              onClick={() => detachPanel(id)}
              aria-label={`Detach ${cfg.shortLabel}`}
              title="Ayrı pencerede aç (Pop Out)"
            >
              ⧉
            </button>
            <button
              type="button"
              className="mc-win-btn"
              onClick={() => setMaximizedPanel(isMax ? null : id)}
              title={isMax ? 'Bölünmüş Görünüme Dön' : 'Paneli Büyüt'}
            >
              {isMax ? '⤡' : '⤢'}
            </button>
            <button
              type="button"
              className="mc-win-btn close"
              onClick={() => togglePanel(id)}
              title="Paneli Gizle"
            >
              ✕
            </button>
          </div>
        </div>
        <div className="mc-window-content">{renderPanelBody(id)}</div>
      </section>
    );
  };

  const dockedTwin = visiblePanels.twin && !detachedPanels.twin;
  const dockedCharts = visiblePanels.charts && !detachedPanels.charts;
  const dockedConsole = visiblePanels.console && !detachedPanels.console;
  const dockedTimeline = visiblePanels.timeline && !detachedPanels.timeline;

  const hasRightPanels = dockedCharts || dockedConsole || dockedTimeline;
  const hasBottomRightPanels = dockedConsole || dockedTimeline;
  const anyDocked = dockedTwin || hasRightPanels;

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
      {/* TOP CONTROL & CONNECTION BAR */}
      <header className="mc-titlebar">
        <div className="mc-titlebar-section">
          <div className="mc-brand">
            <span className="mc-brand-emblem">S</span>
            <div>
              <div className="mc-brand-name">SHERIFF GCS</div>
              <div className="mc-brand-sub">Ground Control &amp; Telemetry Station</div>
            </div>
          </div>

          <div className="mc-divider" />

          <div className="mc-toolbar-group" title="Panelleri göster, gizle veya ayrı pencereden geri tuttur">
            <span className="mc-group-label">VIEWS</span>
            {PANEL_ORDER.map((id) => {
              const cfg = PANEL_CONFIG[id];
              const isDetached = detachedPanels[id];
              const active = visiblePanels[id] && !isDetached;
              return (
                <button
                  key={id}
                  type="button"
                  className={`mc-win-toggle ${active ? 'active' : ''} ${isDetached ? 'detached' : ''}`}
                  onClick={() => togglePanel(id)}
                  title={
                    isDetached
                      ? `${cfg.shortLabel} ayrı pencerede — ana ekrana tutturmak için tıkla`
                      : `${cfg.shortLabel} panelini aç/kapat`
                  }
                >
                  <span className="mc-toggle-led" />
                  <span>{cfg.shortLabel}</span>
                  {isDetached && <span style={{ fontSize: '0.66rem', color: '#fbbf24' }}>↗</span>}
                </button>
              );
            })}
          </div>

          <div className="mc-divider" />

          <div className="mc-toolbar-group">
            <span className="mc-group-label">PRESET</span>
            <button type="button" className="mc-ghost-btn" onClick={() => applyPreset('DEFAULT')}>
              Balanced
            </button>
            <button
              type="button"
              className="mc-ghost-btn"
              onClick={() => applyPreset('PLOTS_FOCUS')}
            >
              Plots Focus
            </button>
          </div>
        </div>

        <div className="mc-titlebar-section">
          <div className="mc-mode-switch">
            <button
              type="button"
              className={mode === 'MOCK' ? 'active' : ''}
              onClick={() => setMode('MOCK')}
            >
              SIM 30Hz
            </button>
            <button
              type="button"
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
                title="Sent as ?key=... query parameter"
              />
              <button type="button" className="mc-ghost-btn" onClick={reconnectWs}>
                Connect
              </button>
            </>
          )}

          <button
            type="button"
            className="mc-drop-btn"
            onClick={simulateDrop10s}
            disabled={isDroppingLink}
            title="Simulate 10s telemetry silence (LINK_LOST within 3s)"
          >
            {isDroppingLink ? 'DROPPING (10s)...' : 'TEST LINK DROP'}
          </button>

          <div className="mc-link-pill" title="Link Packet Loss & Round-Trip Time">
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
        {!anyDocked ? (
          <div className="mc-empty-dock">
            <p>Tüm paneller ayrı pencerelere taşındı.</p>
            <button
              type="button"
              className="mc-redock-btn"
              onClick={() => applyPreset('DEFAULT')}
            >
              ↙ Tüm Panelleri Ana Ekrana Tuttur
            </button>
          </div>
        ) : maximizedPanel && !detachedPanels[maximizedPanel] ? (
          <div className="mc-single-pane">{renderWindowFrame(maximizedPanel)}</div>
        ) : (
          <>
            {dockedTwin && (
              <div
                className="mc-pane"
                style={{
                  width: hasRightPanels ? `${leftWidthPct}%` : '100%',
                }}
              >
                {renderWindowFrame('twin')}
              </div>
            )}

            {dockedTwin && hasRightPanels && (
              <div
                className={`mc-splitter vertical ${activeDrag === 'main-h' ? 'dragging' : ''}`}
                onPointerDown={(e) => startDrag('main-h', e)}
                title="Drag to resize left and right panes"
              />
            )}

            {hasRightPanels && (
              <div
                className="mc-right-dock"
                ref={rightColRef}
                style={{
                  width: dockedTwin ? `calc(${100 - leftWidthPct}% - 8px)` : '100%',
                }}
              >
                {dockedCharts && (
                  <div
                    className="mc-pane"
                    style={{
                      height: hasBottomRightPanels ? `${rightTopHeightPct}%` : '100%',
                    }}
                  >
                    {renderWindowFrame('charts')}
                  </div>
                )}

                {dockedCharts && hasBottomRightPanels && (
                  <div
                    className={`mc-splitter horizontal ${
                      activeDrag === 'right-v' ? 'dragging' : ''
                    }`}
                    onPointerDown={(e) => startDrag('right-v', e)}
                    title="Drag to resize plots and control area"
                  />
                )}

                {hasBottomRightPanels && (
                  <div
                    className="mc-bottom-row"
                    ref={bottomRowRef}
                    style={{
                      height: dockedCharts
                        ? `calc(${100 - rightTopHeightPct}% - 8px)`
                        : '100%',
                    }}
                  >
                    {dockedConsole && (
                      <div
                        className="mc-pane"
                        style={{
                          width: dockedTimeline ? `${rightBottomLeftPct}%` : '100%',
                        }}
                      >
                        {renderWindowFrame('console')}
                      </div>
                    )}

                    {dockedConsole && dockedTimeline && (
                      <div
                        className={`mc-splitter vertical ${
                          activeDrag === 'bottom-h' ? 'dragging' : ''
                        }`}
                        onPointerDown={(e) => startDrag('bottom-h', e)}
                        title="Drag to resize console and event log"
                      />
                    )}

                    {dockedTimeline && (
                      <div
                        className="mc-pane"
                        style={{
                          width: dockedConsole
                            ? `calc(${100 - rightBottomLeftPct}% - 8px)`
                            : '100%',
                        }}
                      >
                        {renderWindowFrame('timeline')}
                      </div>
                    )}
                  </div>
                )}
              </div>
            )}
          </>
        )}
      </main>

      {/* DETACHED PANEL PORTALS */}
      {PANEL_ORDER.map((id) => {
        if (!detachedPanels[id]) return null;
        const cfg = PANEL_CONFIG[id];
        return (
          <DetachedPanelPortal
            key={id}
            panelId={id}
            title={cfg.title}
            roleTag={cfg.roleTag}
            onRedock={() => redockPanel(id)}
          >
            {renderPanelBody(id)}
          </DetachedPanelPortal>
        );
      })}

      {/* BOTTOM SYSTEM TELEMETRY BAR */}
      <footer className="mc-statusbar">
        <div className="mc-status-group">
          <span className="mc-stat">
            <span className="mc-stat-key">PHASE:</span>
            <strong className={`mc-phase-tag phase-${(latest?.phase ?? 'PATROL').toLowerCase()}`}>
              {latest?.phase ?? 'STANDBY'}
            </strong>
          </span>
          <span className="mc-stat">
            <span className="mc-stat-key">TIME:</span>
            <strong>{latest ? `${latest.t.toFixed(2)}s` : '0.00s'}</strong>
          </span>
          <span className="mc-stat">
            <span className="mc-stat-key">SEQ:</span>
            <strong>#{latest?.seq ?? 0}</strong>
          </span>
          <span className="mc-stat">
            <span className="mc-stat-key">SOURCE:</span>
            <strong>{latest?.source?.toUpperCase() ?? mode}</strong>
          </span>
        </div>

        <div className="mc-status-group">
          <span className={`mc-stat ${lowBattery ? 'warn' : ''}`}>
            <span className="mc-stat-key">BATTERY:</span>
            <strong>
              {latest ? `${latest.battery_v.toFixed(2)}V (${batteryPct}%)` : '--.-V'}
            </strong>
          </span>
          <span className={`mc-stat ${latest?.wd === 1 ? 'danger' : 'ok'}`}>
            <span className="mc-stat-key">WATCHDOG:</span>
            <strong>{latest?.wd === 1 ? 'TRIPPED (1)' : 'OK (0)'}</strong>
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