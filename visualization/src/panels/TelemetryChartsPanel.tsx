import React, { useId, useMemo, useState } from 'react';
import { useTelemetry } from '../core/TelemetryProvider';
import type { TelemetryInputPacket } from '../types/sheriff';

interface PlotSeries {
  key: string;
  csvColumn: string;
  label: string;
  unit: string;
  color: string;
  dashed?: boolean;
  accessor: (pkt: TelemetryInputPacket) => number | null;
}

interface EngineeringPlotProps {
  exportSlug: string;
  title: string;
  subtitle: string;
  yAxisLabel: string;
  xAxisLabel?: string;
  yDomain: [number, number];
  yTicks: number[];
  decimals?: number;
  series: PlotSeries[];
  samples: TelemetryInputPacket[];
}

const SVG_W = 540;
const SVG_H = 185;
const PAD_LEFT = 58;
const PAD_RIGHT = 16;
const PAD_TOP = 12;
const PAD_BOTTOM = 36;
const PLOT_W = SVG_W - PAD_LEFT - PAD_RIGHT;
const PLOT_H = SVG_H - PAD_TOP - PAD_BOTTOM;
const WINDOW_SEC = 10.0;
const TICK_STEP_SEC = 2.0;

export function buildPlotCsv(samples: TelemetryInputPacket[], series: PlotSeries[]): string {
  const header = ['t_s', 'seq', ...series.map((s) => s.csvColumn)].join(',');
  const rows = samples.map((pkt) => {
    const values = series.map((s) => {
      const val = s.accessor(pkt);
      return val !== null && Number.isFinite(val) ? String(val) : '';
    });
    return [pkt.t.toFixed(3), String(pkt.seq), ...values].join(',');
  });
  return [header, ...rows].join('\n');
}

const EngineeringPlot: React.FC<EngineeringPlotProps> = ({
  exportSlug,
  title,
  subtitle,
  yAxisLabel,
  xAxisLabel = 'Mission Time t (s)',
  yDomain,
  yTicks,
  decimals = 2,
  series,
  samples,
}) => {
  const clipId = useId().replace(/:/g, '');
  const [hoverIdx, setHoverIdx] = useState<number | null>(null);
  const [exportedFlag, setExportedFlag] = useState<boolean>(false);

  const [yMin, yMax] = yDomain;
  const ySpan = Math.max(1e-6, yMax - yMin);

  // Sabit 10s pencere ve tam 2.0s katlarına kilitli zaman ekseni (sayılar ve çizgiler titremeden akar)
  const { tMin, tTicks } = useMemo(() => {
    const lastT = samples.length > 0 ? samples[samples.length - 1].t : 0;
    const endT = Math.max(WINDOW_SEC, lastT);
    const startT = endT - WINDOW_SEC;

    const firstTick = Math.ceil((startT - 1e-6) / TICK_STEP_SEC) * TICK_STEP_SEC;
    const ticks: number[] = [];
    for (let tick = firstTick; tick <= endT + 1e-6; tick += TICK_STEP_SEC) {
      ticks.push(Math.round(tick * 10) / 10);
    }

    return { tMin: startT, tTicks: ticks };
  }, [samples]);

  const tSpan = WINDOW_SEC;

  const paths = useMemo(() => {
    const toX = (t: number) => PAD_LEFT + ((t - tMin) / tSpan) * PLOT_W;
    const toY = (val: number) => {
      const clamped = Math.max(yMin, Math.min(yMax, val));
      return PAD_TOP + PLOT_H - ((clamped - yMin) / ySpan) * PLOT_H;
    };

    return series.map((s) => {
      let d = '';
      let penDown = false;
      for (const pkt of samples) {
        if (pkt.t < tMin - 0.1) continue;
        const val = s.accessor(pkt);
        if (val === null || !Number.isFinite(val)) {
          penDown = false;
          continue;
        }
        const x = toX(pkt.t).toFixed(1);
        const y = toY(val).toFixed(1);
        d += penDown ? ` L ${x} ${y}` : ` M ${x} ${y}`;
        penDown = true;
      }
      return { ...s, d };
    });
  }, [samples, series, tMin, tSpan, yMin, yMax, ySpan]);

  const mapX = (t: number) => PAD_LEFT + ((t - tMin) / tSpan) * PLOT_W;
  const mapY = (val: number) => {
    const clamped = Math.max(yMin, Math.min(yMax, val));
    return PAD_TOP + PLOT_H - ((clamped - yMin) / ySpan) * PLOT_H;
  };

  const handlePointerMove = (e: React.PointerEvent<SVGSVGElement>) => {
    if (samples.length === 0) return;
    const rect = e.currentTarget.getBoundingClientRect();
    const relX = ((e.clientX - rect.left) / Math.max(1, rect.width)) * SVG_W;
    const targetT = tMin + Math.max(0, Math.min(1, (relX - PAD_LEFT) / PLOT_W)) * tSpan;

    let closestIdx = 0;
    let bestDiff = Infinity;
    for (let i = 0; i < samples.length; i++) {
      const diff = Math.abs(samples[i].t - targetT);
      if (diff < bestDiff) {
        bestDiff = diff;
        closestIdx = i;
      }
    }
    setHoverIdx(closestIdx);
  };

  const handleExportCsv = (e: React.MouseEvent<HTMLButtonElement>) => {
    if (samples.length === 0) return;
    const csvText = buildPlotCsv(samples, series);
    const blob = new Blob([csvText], { type: 'text/csv;charset=utf-8;' });
    const url = URL.createObjectURL(blob);
    const ownerDoc = e.currentTarget.ownerDocument;
    const link = ownerDoc.createElement('a');
    const lastSec = samples[samples.length - 1].t.toFixed(1).replace('.', '_');
    link.href = url;
    link.download = `sheriff_${exportSlug}_t${lastSec}s.csv`;
    ownerDoc.body.appendChild(link);
    link.click();
    ownerDoc.body.removeChild(link);
    URL.revokeObjectURL(url);

    setExportedFlag(true);
    window.setTimeout(() => setExportedFlag(false), 1200);
  };

  const activeSample =
    hoverIdx !== null && samples[hoverIdx]
      ? samples[hoverIdx]
      : samples.length > 0
      ? samples[samples.length - 1]
      : null;

  return (
    <div
      style={{
        background:
          'linear-gradient(155deg, rgba(16, 27, 50, 0.62) 0%, rgba(10, 17, 33, 0.52) 100%)',
        backdropFilter: 'blur(12px) saturate(130%)',
        WebkitBackdropFilter: 'blur(12px) saturate(130%)',
        border: '1px solid rgba(148, 187, 255, 0.24)',
        boxShadow: 'inset 0 1px 0 rgba(219, 234, 254, 0.12)',
        borderRadius: '6px',
        padding: '0.52rem 0.62rem',
        display: 'flex',
        flexDirection: 'column',
        gap: '0.35rem',
      }}
    >
      {/* Plot Title, Live/Hover Legend & Top-Right CSV Export Button */}
      <div
        style={{
          display: 'flex',
          justifyContent: 'space-between',
          alignItems: 'center',
          flexWrap: 'wrap',
          gap: '0.4rem',
        }}
      >
        <div>
          <span style={{ fontSize: '0.76rem', fontWeight: 700, color: '#f8fafc' }}>{title}</span>
          <span style={{ fontSize: '0.67rem', color: '#a5b4cf', marginLeft: '0.45rem' }}>
            {subtitle}
          </span>
        </div>

        <div
          style={{
            display: 'flex',
            alignItems: 'center',
            gap: '0.6rem',
            flexWrap: 'wrap',
            marginLeft: 'auto',
            fontFamily: 'var(--font-mono)',
            fontVariantNumeric: 'tabular-nums',
            fontSize: '0.68rem',
          }}
        >
          {activeSample && (
            <span style={{ color: '#93c5fd' }}>t={activeSample.t.toFixed(2)}s</span>
          )}
          {series.map((s) => {
            const v = activeSample ? s.accessor(activeSample) : null;
            return (
              <span
                key={s.key}
                style={{
                  display: 'inline-flex',
                  alignItems: 'center',
                  gap: '0.28rem',
                  color: '#eef2ff',
                }}
              >
                <span
                  style={{
                    width: '12px',
                    height: '2px',
                    backgroundColor: s.dashed ? 'transparent' : s.color,
                    borderTop: s.dashed ? `2px dashed ${s.color}` : 'none',
                  }}
                />
                <span>{s.label}:</span>
                <strong style={{ color: s.color }}>
                  {v !== null && Number.isFinite(v) ? `${v.toFixed(decimals)}${s.unit}` : 'null'}
                </strong>
              </span>
            );
          })}

          <button
            type="button"
            className="plot-csv-btn"
            onClick={handleExportCsv}
            disabled={samples.length === 0}
            aria-label={`Export ${title} CSV`}
            title={`Bu grafiğin verilerini CSV olarak indir (${samples.length} örnek)`}
          >
            {exportedFlag ? 'CSV ✓' : 'CSV ↓'}
          </button>
        </div>
      </div>

      {/* SVG Coordinate Plane with World-Locked Non-Jittering X & Y Axes */}
      <svg
        viewBox={`0 0 ${SVG_W} ${SVG_H}`}
        style={{ width: '100%', height: '165px', display: 'block', cursor: 'crosshair' }}
        onPointerMove={handlePointerMove}
        onPointerLeave={() => setHoverIdx(null)}
      >
        <defs>
          <clipPath id={`plot-clip-${clipId}`}>
            <rect x={PAD_LEFT} y={PAD_TOP} width={PLOT_W} height={PLOT_H} />
          </clipPath>
          <clipPath id={`axis-label-clip-${clipId}`}>
            <rect
              x={PAD_LEFT - 14}
              y={PAD_TOP + PLOT_H}
              width={PLOT_W + 28}
              height={24}
            />
          </clipPath>
        </defs>

        {/* Plot Background */}
        <rect
          x={PAD_LEFT}
          y={PAD_TOP}
          width={PLOT_W}
          height={PLOT_H}
          fill="rgba(7, 13, 26, 0.68)"
          stroke="rgba(148, 187, 255, 0.22)"
          strokeWidth={1}
        />

        {/* Horizontal Gridlines & Y-Axis Ticks */}
        {yTicks.map((tick) => {
          const y = mapY(tick);
          const isZero = Math.abs(tick) < 1e-6 && yMin < 0 && yMax > 0;
          return (
            <g key={tick}>
              <line
                x1={PAD_LEFT}
                y1={y}
                x2={PAD_LEFT + PLOT_W}
                y2={y}
                stroke={isZero ? 'rgba(147, 197, 253, 0.45)' : 'rgba(148, 187, 255, 0.12)'}
                strokeWidth={isZero ? 1.1 : 1}
                strokeDasharray={isZero ? undefined : '3 3'}
              />
              <line
                x1={PAD_LEFT - 4}
                y1={y}
                x2={PAD_LEFT}
                y2={y}
                stroke="#7c98c7"
                strokeWidth={1}
              />
              <text
                x={PAD_LEFT - 7}
                y={y + 3}
                textAnchor="end"
                fill="#a5b4cf"
                fontSize="9.5"
                fontFamily="var(--font-mono)"
                style={{ fontVariantNumeric: 'tabular-nums' }}
              >
                {tick.toFixed(decimals === 0 ? 0 : 1)}
              </text>
            </g>
          );
        })}

        {/* Clipped World-Anchored Vertical Gridlines & Data Curves */}
        <g clipPath={`url(#plot-clip-${clipId})`}>
          {tTicks.map((tick) => {
            const x = mapX(tick);
            return (
              <line
                key={`grid-${tick}`}
                x1={x}
                y1={PAD_TOP}
                x2={x}
                y2={PAD_TOP + PLOT_H}
                stroke="rgba(148, 187, 255, 0.13)"
                strokeWidth={1}
                strokeDasharray="3 3"
              />
            );
          })}

          {paths.map((p) =>
            p.d ? (
              <path
                key={p.key}
                d={p.d}
                fill="none"
                stroke={p.color}
                strokeWidth={p.dashed ? 1.45 : 1.95}
                strokeDasharray={p.dashed ? '4 3' : undefined}
              />
            ) : null
          )}

          {hoverIdx !== null && samples[hoverIdx] && (
            <line
              x1={mapX(samples[hoverIdx].t)}
              y1={PAD_TOP}
              x2={mapX(samples[hoverIdx].t)}
              y2={PAD_TOP + PLOT_H}
              stroke="#93c5fd"
              strokeWidth={1}
              strokeDasharray="2 2"
            />
          )}
        </g>

        {/* X-Axis Tick Marks & Fixed-Value Labels Locked Directly Below Their Gridlines */}
        <g clipPath={`url(#axis-label-clip-${clipId})`}>
          {tTicks.map((tick) => {
            const x = mapX(tick);
            return (
              <g key={`label-${tick}`}>
                <line
                  x1={x}
                  y1={PAD_TOP + PLOT_H}
                  x2={x}
                  y2={PAD_TOP + PLOT_H + 4}
                  stroke="#7c98c7"
                  strokeWidth={1}
                />
                <text
                  x={x}
                  y={PAD_TOP + PLOT_H + 14}
                  textAnchor="middle"
                  fill="#a5b4cf"
                  fontSize="9.5"
                  fontFamily="var(--font-mono)"
                  style={{ fontVariantNumeric: 'tabular-nums' }}
                >
                  {tick.toFixed(1)}s
                </text>
              </g>
            );
          })}
        </g>

        {/* Primary Y-Axis & X-Axis Border Lines */}
        <line
          x1={PAD_LEFT}
          y1={PAD_TOP}
          x2={PAD_LEFT}
          y2={PAD_TOP + PLOT_H}
          stroke="#7c98c7"
          strokeWidth={1.3}
        />
        <line
          x1={PAD_LEFT}
          y1={PAD_TOP + PLOT_H}
          x2={PAD_LEFT + PLOT_W}
          y2={PAD_TOP + PLOT_H}
          stroke="#7c98c7"
          strokeWidth={1.3}
        />

        {/* Y-Axis Title with Unit */}
        <text
          x={14}
          y={PAD_TOP + PLOT_H / 2}
          transform={`rotate(-90 14 ${PAD_TOP + PLOT_H / 2})`}
          textAnchor="middle"
          fill="#dbeafe"
          fontSize="10"
          fontWeight="600"
        >
          {yAxisLabel}
        </text>

        {/* X-Axis Title with Unit */}
        <text
          x={PAD_LEFT + PLOT_W / 2}
          y={SVG_H - 5}
          textAnchor="middle"
          fill="#dbeafe"
          fontSize="10"
          fontWeight="600"
        >
          {xAxisLabel}
        </text>
      </svg>
    </div>
  );
};

export const TelemetryChartsPanel: React.FC = () => {
  const { history } = useTelemetry();

  return (
    <div className="panel-card" style={{ gap: '0.6rem' }}>
      <p className="panel-subhint">
        Sliding 10 s telemetry window — hover any plot for exact coordinates or export CSV.
      </p>

      <EngineeringPlot
        exportSlug="wheel_velocities"
        title="1. Skid-Steer Wheel Velocities"
        subtitle="Measured vs Reference (vl, vr)"
        yAxisLabel="Velocity (m/s)"
        yDomain={[-0.2, 1.4]}
        yTicks={[0.0, 0.4, 0.8, 1.2]}
        decimals={2}
        samples={history}
        series={[
          {
            key: 'vl',
            csvColumn: 'vl_mps',
            label: 'Left Meas',
            unit: 'm/s',
            color: '#60a5fa',
            accessor: (p) => p.vl,
          },
          {
            key: 'vl_ref',
            csvColumn: 'vl_ref_mps',
            label: 'Left Ref',
            unit: 'm/s',
            color: '#bfdbfe',
            dashed: true,
            accessor: (p) => p.vl_ref,
          },
          {
            key: 'vr',
            csvColumn: 'vr_mps',
            label: 'Right Meas',
            unit: 'm/s',
            color: '#34d399',
            accessor: (p) => p.vr,
          },
          {
            key: 'vr_ref',
            csvColumn: 'vr_ref_mps',
            label: 'Right Ref',
            unit: 'm/s',
            color: '#a7f3d0',
            dashed: true,
            accessor: (p) => p.vr_ref,
          },
        ]}
      />

      <EngineeringPlot
        exportSlug="lateral_tracking_error"
        title="2. Optical Lateral Tracking Error"
        subtitle="Horizontal pixel offset from image center (err_x)"
        yAxisLabel="Error (px)"
        yDomain={[-320, 320]}
        yTicks={[-320, -160, 0, 160, 320]}
        decimals={1}
        samples={history}
        series={[
          {
            key: 'err_x',
            csvColumn: 'err_x_px',
            label: 'Lateral err_x',
            unit: 'px',
            color: '#fbbf24',
            accessor: (p) => p.err_x,
          },
        ]}
      />

      <EngineeringPlot
        exportSlug="gimbal_heading_angles"
        title="3. Camera Gimbal Pan & Heading Error"
        subtitle="Turret azimuth vs vehicle heading offset"
        yAxisLabel="Angle (deg)"
        yDomain={[-80, 80]}
        yTicks={[-75, -35, 0, 35, 75]}
        decimals={1}
        samples={history}
        series={[
          {
            key: 'pan_deg',
            csvColumn: 'pan_deg',
            label: 'Pan Angle',
            unit: '°',
            color: '#38bdf8',
            accessor: (p) => p.pan_deg,
          },
          {
            key: 'heading_err_deg',
            csvColumn: 'heading_err_deg',
            label: 'Heading Err',
            unit: '°',
            color: '#c084fc',
            dashed: true,
            accessor: (p) => p.heading_err_deg,
          },
        ]}
      />

      <EngineeringPlot
        exportSlug="target_range"
        title="4. Target Range"
        subtitle="Estimated distance to OUTLAW (m)"
        yAxisLabel="Distance (m)"
        yDomain={[0, 3.0]}
        yTicks={[0.0, 0.5, 1.5, 2.5]}
        decimals={2}
        samples={history}
        series={[
          {
            key: 'target_dist_m',
            csvColumn: 'target_dist_m',
            label: 'Target Dist',
            unit: 'm',
            color: '#34d399',
            accessor: (p) => p.target_dist_m,
          },
        ]}
      />
    </div>
  );
};