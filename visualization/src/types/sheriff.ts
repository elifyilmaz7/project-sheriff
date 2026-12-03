export type MissionPhase =
  | 'PATROL'
  | 'ACQUIRE'
  | 'PURSUIT'
  | 'LOST'
  | 'APPROACH'
  | 'ALIGN'
  | 'DOCUMENT'
  | 'NOTIFY';

export interface TelemetryInputPacket {
  type: 'telemetry';
  source: 'sheriff' | 'sim';
  seq: number;
  t: number;
  phase: MissionPhase;
  visible: boolean;
  det_source: 'YOLO' | 'KALMAN' | null;
  err_x: number | null;
  ex_norm: number | null;
  w: number | null;
  conf: number | null;
  target_dist_m: number | null;
  pan_deg: number;
  heading_err_deg: number;
  target_heading_deg: number | null;
  vl_ref: number;
  vr_ref: number;
  vl: number;
  vr: number;
  motors_m4: [number, number, number, number];
  tof: [number | null, number | null, number | null];
  battery_v: number;
  wd: number;
  capture_count_s: number;
}

export interface MissionEventPacket {
  type: 'event';
  source: 'sheriff' | 'sim';
  seq: number;
  t: number;
  event: string;
  phase: MissionPhase;
}

export interface AckPacket {
  type: 'ack';
  cmd_id: number;
  ok: boolean;
  reason?: string;
}

export interface OperatorOutputCommand {
  cmd_id: number;
  type: 'COMMAND' | 'TUNE_PARAMS' | 'SERVO_OVERRIDE';
  action?: 'START_MISSION' | 'STOP';
  servo_pid?: [number, number, number];
  steer_pid?: [number, number, number];
  speed_pid?: [number, number, number];
  vmax?: number;
  w_ref?: number;
  capture_dist_m?: number;
  capture_time_s?: number;
  servo_override_en?: boolean;
  servo_override_deg?: number;
}

export interface LinkMetricsPacket {
  type: 'link';
  status?: string;
  loss_rate: number;
  rtt_ms: number;
}