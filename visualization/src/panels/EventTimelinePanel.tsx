import React from 'react';
import { useTelemetry } from '../core/TelemetryProvider';
import { exportEventsToCsv } from './csvExporter';
import type { MissionPhase } from '../types/sheriff';

const phases: MissionPhase[] = [
  'PATROL',
  'ACQUIRE',
  'PURSUIT',
  'LOST',
  'APPROACH',
  'ALIGN',
  'DOCUMENT',
  'NOTIFY',
];

export const EventTimelinePanel: React.FC = () => {
  const { latest, events, linkStatus } = useTelemetry();

  const currentPhase = latest?.phase;

  return (
    <div className="panel-card">
      <h3>PNL-04: FSM Phase, Event Log & CSV Export</h3>

      <div style={{ marginBottom: '15px' }}>
        <p>
          Current Phase: <strong>{currentPhase ?? 'N/A'}</strong>
        </p>

        <p>
          Detection Source: <strong>{latest?.det_source ?? 'NONE'}</strong>
        </p>

        <p>
          Link Status: <strong>{linkStatus}</strong>
        </p>
      </div>

      <h4>FSM Phase Indicators</h4>

      <div
        style={{
          display: 'flex',
          flexWrap: 'wrap',
          gap: '8px',
          marginBottom: '20px',
        }}
      >
        {phases.map(phase => (
          <span
            key={phase}
            style={{
              padding: '8px 12px',
              borderRadius: '6px',
              background:
                currentPhase === phase ? '#166534' : '#263449',
              color: '#ffffff',
              fontSize: '12px',
              fontWeight: 'bold',
            }}
          >
            {phase}
          </span>
        ))}
      </div>

      <h4>Detection Indicators</h4>

      <div style={{ display: 'flex', gap: '10px', marginBottom: '20px' }}>
        <span>
          YOLO: {latest?.det_source === 'YOLO' ? '🟢 ACTIVE' : '⚪ INACTIVE'}
        </span>

        <span>
          KALMAN: {latest?.det_source === 'KALMAN' ? '🟢 ACTIVE' : '⚪ INACTIVE'}
        </span>
      </div>

      <div
        style={{
          display: 'flex',
          justifyContent: 'space-between',
          alignItems: 'center',
          marginBottom: '10px',
        }}
      >
        <h4>Event Log ({events.length})</h4>

        <button
          onClick={() => exportEventsToCsv(events)}
          style={{
            padding: '8px 12px',
            background: '#2563eb',
            color: 'white',
            border: 'none',
            borderRadius: '6px',
            cursor: 'pointer',
          }}
        >
          Export CSV
        </button>
      </div>

      <div
        style={{
          maxHeight: '220px',
          overflowY: 'auto',
          background: '#0b1220',
          padding: '10px',
          borderRadius: '6px',
        }}
      >
        {events.length === 0 ? (
          <p>No events recorded yet.</p>
        ) : (
          [...events].reverse().map((event, index) => (
            <div
              key={`${event.seq}-${index}`}
              style={{
                padding: '8px',
                borderBottom: '1px solid #263449',
                fontSize: '12px',
              }}
            >
              <strong>{event.phase}</strong> — {event.event}
              <br />
              <span style={{ color: '#94a3b8' }}>
                Source: {event.source} | Sequence: {event.seq} | Time: {event.t}
              </span>
            </div>
          ))
        )}
      </div>
    </div>
  );
};