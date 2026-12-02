import React from 'react';
import './TelemetryChart.css';
interface TelemetryChartProps {
  title: string;
  data: (number | null)[];
  color: string;
  unit?: string;
}

export const TelemetryChart: React.FC<TelemetryChartProps> = ({
  title,
  data,
  color,
  unit = '',
}) => {
  const width = 400;
  const height = 140;
  const padding = 20;

  const validValues = data.filter(
    (value): value is number => value !== null && Number.isFinite(value)
  );

  const min = validValues.length ? Math.min(...validValues) : 0;
  const max = validValues.length ? Math.max(...validValues) : 1;
  const range = max - min || 1;

  const points = data
    .map((value, index) => {
      if (value === null || !Number.isFinite(value)) return null;

      const x =
        padding +
        (index / Math.max(data.length - 1, 1)) * (width - padding * 2);

      const y =
        height -
        padding -
        ((value - min) / range) * (height - padding * 2);

      return `${x},${y}`;
    });

  const path = points.reduce<string[]>((segments, point) => {
    if (point === null) {
      segments.push('');
    } else {
      const previous = segments[segments.length - 1];
      segments[segments.length - 1] = previous
        ? `${previous} ${point}`
        : point;
    }
    return segments;
  }, ['']);

  return (
    <div className="telemetry-chart">
      <h4>{title}</h4>
      <svg viewBox={`0 0 ${width} ${height}`} role="img" aria-label={title}>
        {path.filter(Boolean).map((segment, index) => (
          <polyline
            key={index}
            points={segment}
            fill="none"
            stroke={color}
            strokeWidth="2"
            strokeLinejoin="round"
            strokeLinecap="round"
          />
        ))}
      </svg>
      <small>
        {validValues.length > 0
          ? `Latest: ${validValues[validValues.length - 1]} ${unit}`
          : 'Waiting for data...'}
      </small>
    </div>
  );
};