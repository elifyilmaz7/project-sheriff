# Message formats between SHERIFF, the Server and the UI

from enum import Enum
from typing import List, Literal, Optional

from pydantic import BaseModel, ConfigDict, Field, model_validator
from pydantic_core import PydanticCustomError

PAN_LIMIT = 75.0      # deg
SPEED_LIMIT = 1.5     # m/s
TOF_MAX = 2000        # mm
IMAGE_WIDTH = 640     # px


# The 8 mission phases reported by Control
class Phase(str, Enum):
    PATROL = "PATROL"
    ACQUIRE = "ACQUIRE"
    PURSUIT = "PURSUIT"
    LOST = "LOST"
    APPROACH = "APPROACH"
    ALIGN = "ALIGN"
    DOCUMENT = "DOCUMENT"
    NOTIFY = "NOTIFY"


# Events the vehicle sends when something happens
class EventName(str, Enum):
    PHASE_CHANGE = "PHASE_CHANGE"
    TARGET_FOUND = "TARGET_FOUND"
    TARGET_LOST = "TARGET_LOST"
    TARGET_STOPPED = "TARGET_STOPPED"
    OBSTACLE_STOP = "OBSTACLE_STOP"
    CAPTURE_LOGGED = "CAPTURE_LOGGED"
    WATCHDOG_TRIP = "WATCHDOG_TRIP"
    LOW_BATTERY = "LOW_BATTERY"


# Base class for all messages
class Message(BaseModel):
    model_config = ConfigDict(extra="forbid")  # unknown fields are rejected


# Live vehicle state, sent about 30 times per second
class Telemetry(Message):
    type: Literal["telemetry"]
    source: Literal["sheriff", "sim"]
    seq: int = Field(ge=0)
    t: float = Field(ge=0)
    phase: Phase
    visible: bool
    det_source: Optional[Literal["YOLO", "KALMAN"]] = None
    err_x: Optional[float] = Field(None, ge=-IMAGE_WIDTH / 2, le=IMAGE_WIDTH / 2)
    ex_norm: Optional[float] = Field(None, ge=-1, le=1)
    w: Optional[float] = Field(None, ge=0, le=IMAGE_WIDTH)
    conf: Optional[float] = Field(None, ge=0, le=1)
    target_dist_m: Optional[float] = Field(None, ge=0)
    pan_deg: float = Field(ge=-PAN_LIMIT, le=PAN_LIMIT)
    heading_err_deg: Optional[float] = Field(None, ge=-PAN_LIMIT, le=PAN_LIMIT)
    target_heading_deg: Optional[float] = Field(None, ge=-180, le=180)
    vl_ref: float = Field(ge=-SPEED_LIMIT, le=SPEED_LIMIT)
    vr_ref: float = Field(ge=-SPEED_LIMIT, le=SPEED_LIMIT)
    vl: float = Field(ge=-SPEED_LIMIT, le=SPEED_LIMIT)
    vr: float = Field(ge=-SPEED_LIMIT, le=SPEED_LIMIT)
    motors_m4: List[float] = Field(min_length=4, max_length=4)
    tof: List[Optional[int]] = Field(min_length=3, max_length=3)
    battery_v: float = Field(ge=0, le=20)
    wd: Literal[0, 1]
    capture_count_s: int = Field(ge=0)

    @model_validator(mode="after")
    def check(self):
        for v in self.motors_m4:
            if abs(v) > SPEED_LIMIT:
                raise PydanticCustomError("out_of_range", "motors_m4 value out of range")
        for r in self.tof:
            if r is not None and not 0 <= r <= TOF_MAX:
                raise PydanticCustomError("out_of_range", "tof value out of range")
        # no target in PATROL and LOST, so these must be null
        if self.phase in (Phase.PATROL, Phase.LOST):
            if self.err_x is not None or self.ex_norm is not None or self.w is not None or self.conf is not None:
                raise PydanticCustomError("inconsistent", "target values must be null in PATROL and LOST")
        if self.visible and (self.err_x is None or self.w is None or self.conf is None):
            raise PydanticCustomError("inconsistent", "visible target needs err_x, w and conf")
        return self


# A single event such as target found or capture logged
class Event(Message):
    type: Literal["event"]
    source: Literal["sheriff", "sim"]
    seq: int = Field(ge=0)
    t: float = Field(ge=0)
    event: EventName
    phase: Phase
    data: Optional[dict] = None  # extra values like first err_x, w, conf


# "I am alive" message, sent once per second
class Heartbeat(Message):
    type: Literal["heartbeat"]
    source: Literal["sheriff", "sim"]
    seq: int = Field(ge=0)
    t: float = Field(ge=0)


# Sent to measure the round-trip delay
class Ping(Message):
    type: Literal["ping"]
    id: int


# Reply to a ping with the same id
class Pong(Message):
    type: Literal["pong"]
    id: int


# Answer to a command: accepted or rejected with a reason
class Ack(Message):
    type: Literal["ack"] = "ack"
    cmd_id: int
    ok: bool
    reason: Optional[str] = None


# Connection status the Server sends to the UI
class Link(Message):
    type: Literal["link"] = "link"
    status: Literal["CONNECTED", "LINK_LOST"]
    loss_rate: float = Field(ge=0, le=1)
    rtt_ms: Optional[float] = None


# Start or stop the mission
class Command(Message):
    cmd_id: int
    type: Literal["COMMAND"]
    action: Literal["START_MISSION", "STOP"]


# Change PID gains, max speed or capture settings while running
class TuneParams(Message):
    cmd_id: int
    type: Literal["TUNE_PARAMS"]
    servo_pid: Optional[List[float]] = Field(None, min_length=3, max_length=3)
    steer_pid: Optional[List[float]] = Field(None, min_length=3, max_length=3)
    speed_pid: Optional[List[float]] = Field(None, min_length=3, max_length=3)
    vmax: Optional[float] = Field(None, gt=0, le=SPEED_LIMIT)
    w_ref: Optional[float] = Field(None, gt=0, le=IMAGE_WIDTH)
    capture_dist_m: Optional[float] = Field(None, gt=0)
    capture_time_s: Optional[int] = Field(None, gt=0)

    @model_validator(mode="after")
    def check(self):
        for gains in (self.servo_pid, self.steer_pid, self.speed_pid):
            if gains is not None and min(gains) < 0:
                raise PydanticCustomError("out_of_range", "PID gains cannot be negative")
        # only changed values are sent, but at least one is needed
        if not self.model_dump(exclude={"cmd_id", "type"}, exclude_none=True):
            raise PydanticCustomError("missing_field", "nothing to change")
        return self


# Set the camera angle manually or return to automatic tracking
class ServoOverride(Message):
    cmd_id: int
    type: Literal["SERVO_OVERRIDE"]
    servo_override_en: bool
    servo_override_deg: Optional[float] = Field(None, ge=-PAN_LIMIT, le=PAN_LIMIT)

    @model_validator(mode="after")
    def check(self):
        if self.servo_override_en and self.servo_override_deg is None:
            raise PydanticCustomError("missing_field", "angle needed when override is on")
        return self


# Which class checks which message type
VEHICLE_MESSAGES = {"telemetry": Telemetry, "event": Event, "heartbeat": Heartbeat,
                    "ping": Ping, "pong": Pong, "ack": Ack}
COMMANDS = {"COMMAND": Command, "TUNE_PARAMS": TuneParams, "SERVO_OVERRIDE": ServoOverride}
