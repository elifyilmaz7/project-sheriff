import React from 'react';
import { afterEach, beforeEach, describe, expect, it, vi } from 'vitest';
import { act, fireEvent, render, screen } from '@testing-library/react';
import { TelemetryProvider, useTelemetry } from '../core/TelemetryProvider';
import {
  buildAuthenticatedWsUrl,
  formatAckStatus,
  validateMockCommand,
} from '../core/validation';
import { CommandConsolePanel } from '../panels/CommandConsolePanel';

describe('1. validateMockCommand (server/schemas.py uyumu)', () => {
  it('geçerli parametreleri kabul eder (w_ref 0-640 ve tam sayı capture_time_s)', () => {
    const res = validateMockCommand({
      type: 'TUNE_PARAMS',
      cmd_id: 1,
      vmax: 1.2,
      w_ref: 640,
      capture_dist_m: 0.5,
      capture_time_s: 4,
      servo_pid: [1.0, 0.1, 0.05],
      steer_pid: [1.5, 0.0, 0.2],
      speed_pid: [1.0, 0.1, 0.05],
    });
    expect(res.ok).toBe(true);
  });

  it('sınır dışı veya ondalıklı capture_time_s değerlerini reddeder', () => {
    const badWRef = validateMockCommand({
      type: 'TUNE_PARAMS',
      cmd_id: 2,
      w_ref: 641,
    });
    expect(badWRef.ok).toBe(false);

    const floatTime = validateMockCommand({
      type: 'TUNE_PARAMS',
      cmd_id: 3,
      capture_time_s: 2.5,
    });
    expect(floatTime.ok).toBe(false);
    expect(floatTime.reason).toContain('integer');
  });

  it('erişim anahtarını URL query parametresi (?key=...) olarak ekler', () => {
    expect(buildAuthenticatedWsUrl('ws://localhost:8000/ws/ui', 'secret123')).toBe(
      'ws://localhost:8000/ws/ui?key=secret123'
    );
  });

  it('timeout cevabını Rejected yerine Not Confirmed olarak formatlar', () => {
    const formatted = formatAckStatus({
      type: 'ack',
      cmd_id: 9,
      ok: false,
      reason: 'timeout',
    });
    expect(formatted.label).toContain('Not Confirmed');
    expect(formatted.label).not.toContain('Rejected');
  });
});

describe('2. Sahte telemetri şema doğrulaması', () => {
  beforeEach(() => {
    vi.useFakeTimers();
  });

  afterEach(() => {
    vi.useRealTimers();
  });

  it('sunucunun TelemetryInputPacket mesaj formatına uygun paket üretir', () => {
    const captured: { latest: ReturnType<typeof useTelemetry>['latest'] } = {
      latest: null,
    };

    const Probe: React.FC = () => {
      const { latest } = useTelemetry();
      captured.latest = latest;
      return null;
    };

    render(
      <TelemetryProvider>
        <Probe />
      </TelemetryProvider>
    );

    act(() => {
      vi.advanceTimersByTime(100);
    });

    const pkt = captured.latest;
    expect(pkt).not.toBeNull();
    expect(pkt?.type).toBe('telemetry');
    expect(pkt?.source).toBe('sim');
    expect(typeof pkt?.seq).toBe('number');
    expect(typeof pkt?.t).toBe('number');
    expect(typeof pkt?.visible).toBe('boolean');
    expect(pkt?.motors_m4).toHaveLength(4);
    expect(pkt?.tof).toHaveLength(3);
    expect(typeof pkt?.battery_v).toBe('number');
    expect([0, 1]).toContain(pkt?.wd);
  });
});

describe('3. Komut butonları doğru JSON üretir ve capture_time_s tam sayıdır', () => {
  it('START MISSION ve Send Tuning butonları beklenen JSON yükünü üretir', () => {
    render(
      <TelemetryProvider>
        <CommandConsolePanel />
      </TelemetryProvider>
    );

    fireEvent.click(screen.getByText('START MISSION'));
    const preEl = document.querySelector('pre');
    expect(preEl?.textContent).toContain('"type":"COMMAND"');
    expect(preEl?.textContent).toContain('"action":"START_MISSION"');

    const timeInput = screen.getByLabelText('Capture Time (s)') as HTMLInputElement;
    fireEvent.change(timeInput, { target: { value: '5.8' } });
    fireEvent.click(screen.getByText('Send Tuning'));

    const updatedPre = document.querySelector('pre');
    const parsed = JSON.parse(updatedPre?.textContent ?? '{}');
    expect(parsed.type).toBe('TUNE_PARAMS');
    expect(Number.isInteger(parsed.capture_time_s)).toBe(true);
    expect(parsed.capture_time_s).toBe(5);
  });
});

describe('4. Watchdog (UI-T4) ve 5. Bağlantısız LIVE WS davranışı', () => {
  beforeEach(() => {
    vi.useFakeTimers();
  });

  afterEach(() => {
    vi.useRealTimers();
  });

  it('3 saniye veri gelmezse LINK_LOST gösterir (UI-T4)', () => {
    const StatusProbe: React.FC = () => {
      const { linkStatus, simulateDrop10s } = useTelemetry();
      return (
        <div>
          <span data-testid="link-state">{linkStatus}</span>
          <button onClick={simulateDrop10s}>Drop</button>
        </div>
      );
    };

    render(
      <TelemetryProvider>
        <StatusProbe />
      </TelemetryProvider>
    );

    act(() => {
      vi.advanceTimersByTime(100);
    });
    expect(screen.getByTestId('link-state').textContent).toBe('CONNECTED');

    fireEvent.click(screen.getByText('Drop'));
    act(() => {
      vi.advanceTimersByTime(3500);
    });
    expect(screen.getByTestId('link-state').textContent).toBe('LINK_LOST');
  });

  it('LIVE WS modunda bağlantı yokken komut gönderilince "not connected" gösterir', () => {
    class ClosedWebSocket {
      static OPEN = 1;
      readyState = 3;
      onopen: (() => void) | null = null;
      onmessage: ((e: MessageEvent) => void) | null = null;
      onerror: (() => void) | null = null;
      onclose: (() => void) | null = null;
      send = vi.fn();
      close = vi.fn();
    }
    vi.stubGlobal('WebSocket', ClosedWebSocket);

    const SwitchToWs: React.FC = () => {
      const { setMode } = useTelemetry();
      return <button onClick={() => setMode('WS')}>Switch WS</button>;
    };

    render(
      <TelemetryProvider>
        <SwitchToWs />
        <CommandConsolePanel />
      </TelemetryProvider>
    );

    fireEvent.click(screen.getByText('Switch WS'));
    fireEvent.click(screen.getByText('START MISSION'));

    expect(screen.getByTestId('ack-status-banner').textContent).toContain('not connected');
    vi.unstubAllGlobals();
  });
});