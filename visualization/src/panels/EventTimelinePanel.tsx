import React from 'react';
import { useTelemetry } from '../core/TelemetryProvider';

export const EventTimelinePanel: React.FC = () => {
  const { events, clearEvents } = useTelemetry();

  return (
    <div className="panel-card">
      <div className="evt-toolbar">
        <span>State transitions &amp; mission events ({events.length})</span>
        <button type="button" className="mc-ghost-btn" onClick={clearEvents}>
          Clear Log
        </button>
      </div>

      <div className="evt-list">
        {events.length === 0 ? (
          <div style={{ padding: '0.75rem', fontSize: '0.72rem', color: '#6b7280' }}>
            No state transition events recorded yet.
          </div>
        ) : (
          [...events].reverse().map((evt, idx) => (
            <div key={`${evt.seq}-${evt.event}-${idx}`} className="evt-row">
              <span style={{ color: '#9ca3af' }}>{evt.t.toFixed(2)}s</span>
              <span
                className={`mc-phase-tag phase-${(evt.phase ?? 'PATROL').toLowerCase()}`}
                style={{ textAlign: 'center' }}
              >
                {evt.phase ?? 'INFO'}
              </span>
              <span style={{ color: '#e5e7eb', overflow: 'hidden', textOverflow: 'ellipsis' }}>
                {evt.event}
              </span>
            </div>
          ))
        )}
      </div>
    </div>
  );
};