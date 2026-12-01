import type { MissionEventPacket } from '../types/sheriff';

export const exportEventsToCsv = (events: MissionEventPacket[]) => {
  if (events.length === 0) {
    alert('No events available to export.');
    return;
  }

  const headers = ['Timestamp', 'Source', 'Sequence', 'Event', 'Phase'];

  const rows = events.map(event => [
    event.t,
    event.source,
    event.seq,
    event.event,
    event.phase,
  ]);

  const csvContent = [
    headers.join(','),
    ...rows.map(row =>
      row.map(value => `"${String(value).replace(/"/g, '""')}"`).join(',')
    ),
  ].join('\n');

  const blob = new Blob([csvContent], {
    type: 'text/csv;charset=utf-8;',
  });

  const url = URL.createObjectURL(blob);
  const link = document.createElement('a');

  const timestamp = new Date().toISOString().replace(/[:.]/g, '-');

  link.href = url;
  link.download = `sheriff-events-${timestamp}.csv`;
  link.click();

  URL.revokeObjectURL(url);
};