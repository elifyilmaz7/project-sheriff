import type { AckPacket, OperatorOutputCommand } from '../types/sheriff';

/**
 * server/schemas.py ile birebir uyumlu parametre sınırları
 */
export const TUNING_LIMITS = {
  vmax: { min: 0.05, max: 2.0, step: 0.05 },
  w_ref: { min: 0, max: 640, step: 5 },
  capture_dist_m: { min: 0.2, max: 5.0, step: 0.05 },
  capture_time_s: { min: 1, max: 15, step: 1, integer: true },
  pid: { min: 0, max: 50, step: 0.05 },
  servo_override_deg: { min: -90, max: 90, step: 1 },
} as const;

export function validateMockCommand(cmd: OperatorOutputCommand): AckPacket {
  if (cmd.type === 'TUNE_PARAMS') {
    if (
      cmd.vmax !== undefined &&
      (!Number.isFinite(cmd.vmax) ||
        cmd.vmax < TUNING_LIMITS.vmax.min ||
        cmd.vmax > TUNING_LIMITS.vmax.max)
    ) {
      return { type: 'ack', cmd_id: cmd.cmd_id, ok: false, reason: 'out_of_range: vmax' };
    }

    if (
      cmd.w_ref !== undefined &&
      (!Number.isFinite(cmd.w_ref) ||
        cmd.w_ref < TUNING_LIMITS.w_ref.min ||
        cmd.w_ref > TUNING_LIMITS.w_ref.max)
    ) {
      return { type: 'ack', cmd_id: cmd.cmd_id, ok: false, reason: 'out_of_range: w_ref' };
    }

    if (
      cmd.capture_dist_m !== undefined &&
      (!Number.isFinite(cmd.capture_dist_m) ||
        cmd.capture_dist_m < TUNING_LIMITS.capture_dist_m.min ||
        cmd.capture_dist_m > TUNING_LIMITS.capture_dist_m.max)
    ) {
      return {
        type: 'ack',
        cmd_id: cmd.cmd_id,
        ok: false,
        reason: 'out_of_range: capture_dist_m',
      };
    }

    if (cmd.capture_time_s !== undefined) {
      if (!Number.isInteger(cmd.capture_time_s)) {
        return {
          type: 'ack',
          cmd_id: cmd.cmd_id,
          ok: false,
          reason: 'invalid_type: capture_time_s must be integer',
        };
      }
      if (
        cmd.capture_time_s < TUNING_LIMITS.capture_time_s.min ||
        cmd.capture_time_s > TUNING_LIMITS.capture_time_s.max
      ) {
        return {
          type: 'ack',
          cmd_id: cmd.cmd_id,
          ok: false,
          reason: 'out_of_range: capture_time_s',
        };
      }
    }

    const pidGroups = [cmd.servo_pid, cmd.steer_pid, cmd.speed_pid];
    for (const pid of pidGroups) {
      if (pid !== undefined) {
        if (!Array.isArray(pid) || pid.length !== 3) {
          return { type: 'ack', cmd_id: cmd.cmd_id, ok: false, reason: 'invalid_pid_tuple' };
        }
        if (
          pid.some(
            (gain) =>
              !Number.isFinite(gain) ||
              gain < TUNING_LIMITS.pid.min ||
              gain > TUNING_LIMITS.pid.max
          )
        ) {
          return { type: 'ack', cmd_id: cmd.cmd_id, ok: false, reason: 'out_of_range: pid' };
        }
      }
    }
  }

  if (cmd.type === 'SERVO_OVERRIDE') {
    if (
      cmd.servo_override_deg !== undefined &&
      (!Number.isFinite(cmd.servo_override_deg) ||
        cmd.servo_override_deg < TUNING_LIMITS.servo_override_deg.min ||
        cmd.servo_override_deg > TUNING_LIMITS.servo_override_deg.max)
    ) {
      return {
        type: 'ack',
        cmd_id: cmd.cmd_id,
        ok: false,
        reason: 'out_of_range: servo_override_deg',
      };
    }
  }

  return { type: 'ack', cmd_id: cmd.cmd_id, ok: true };
}

/**
 * Erişim anahtarını URL'ye güvenli biçimde ?key=... olarak ekler
 */
export function buildAuthenticatedWsUrl(baseUrl: string, accessKey: string): string {
  const cleanUrl = baseUrl.trim();
  const cleanKey = accessKey.trim();
  if (!cleanKey) return cleanUrl;

  try {
    const urlObj = new URL(cleanUrl);
    urlObj.searchParams.set('key', cleanKey);
    return urlObj.toString();
  } catch {
    const separator = cleanUrl.includes('?') ? '&' : '?';
    return `${cleanUrl}${separator}key=${encodeURIComponent(cleanKey)}`;
  }
}

export type AckTone = 'idle' | 'confirmed' | 'pending' | 'disconnected' | 'rejected';

export function formatAckStatus(ack: AckPacket | null): { label: string; tone: AckTone } {
  if (!ack) {
    return { label: 'Ready', tone: 'idle' };
  }
  if (ack.ok) {
    return { label: `Confirmed (#${ack.cmd_id})`, tone: 'confirmed' };
  }

  const normalizedReason = (ack.reason ?? '').trim().toLowerCase();
  if (normalizedReason === 'not connected') {
    return { label: 'not connected', tone: 'disconnected' };
  }
  if (normalizedReason === 'timeout') {
    return { label: `Not Confirmed (timeout #${ack.cmd_id})`, tone: 'pending' };
  }

  return {
    label: `Rejected${ack.reason ? `: ${ack.reason}` : ''}`,
    tone: 'rejected',
  };
}