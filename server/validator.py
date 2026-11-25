# Checks incoming messages with schemas.py, bad messages are rejected and counted

import json

from pydantic import ValidationError

from server.schemas import COMMANDS, VEHICLE_MESSAGES, Ack

# pydantic error type -> reason we send back
REASONS = {
    "missing": "missing_field",
    "missing_field": "missing_field",
    "extra_forbidden": "unknown_field",
    "greater_than": "out_of_range",
    "greater_than_equal": "out_of_range",
    "less_than": "out_of_range",
    "less_than_equal": "out_of_range",
    "too_short": "out_of_range",
    "too_long": "out_of_range",
    "out_of_range": "out_of_range",
    "enum": "unknown_value",
    "literal_error": "unknown_value",
    "inconsistent": "inconsistent",
}


# Outcome of a check: ok or not, the message, and the reason if rejected
class Result:
    def __init__(self, ok, message=None, msg_type=None, reason=None, detail="", cmd_id=None):
        self.ok = ok
        self.message = message
        self.msg_type = msg_type
        self.reason = reason
        self.detail = detail
        self.cmd_id = cmd_id


# Checks messages from the vehicle and commands from the UI
class Validator:
    # Starts with empty seq history and counters
    def __init__(self):
        self.last_seq = {}  # (source, type) -> last seq
        self.accepted = 0
        self.rejected = {}  # reason -> count

    # Checks a message coming from the vehicle, including its seq
    def check_vehicle(self, raw):
        result = self.check(raw, VEHICLE_MESSAGES)
        if result.ok and result.msg_type in ("telemetry", "event", "heartbeat"):
            result = self.check_seq(result)
        return self.count(result)

    # Checks a command coming from the UI
    def check_command(self, raw):
        return self.count(self.check(raw, COMMANDS))

    # Builds the ack for a rejected command
    def make_ack(self, result):
        if result.ok or result.cmd_id is None:
            return None
        return Ack(cmd_id=result.cmd_id, ok=False, reason=result.reason)

    # Call when the vehicle reconnects, its counters start again
    def reset_seq(self):
        self.last_seq = {}

    # Reads the JSON, finds the right class by "type" and lets pydantic check it
    def check(self, raw, models):
        try:
            data = raw if isinstance(raw, dict) else json.loads(raw)
        except (ValueError, TypeError):
            return Result(False, reason="bad_json", detail="not valid JSON")
        if not isinstance(data, dict):
            return Result(False, reason="bad_json", detail="not a JSON object")

        msg_type = data.get("type")
        cmd_id = data.get("cmd_id") if isinstance(data.get("cmd_id"), int) else None
        if msg_type not in models:
            return Result(False, msg_type=msg_type, reason="unknown_type", detail=f"unknown type {msg_type}", cmd_id=cmd_id)

        try:
            message = models[msg_type].model_validate(data)
        except ValidationError as e:
            errors = e.errors()
            reason = REASONS.get(errors[0]["type"], "wrong_type")
            detail = "; ".join(f"{'.'.join(map(str, err['loc']))}: {err['msg']}" for err in errors)
            return Result(False, msg_type=msg_type, reason=reason, detail=detail, cmd_id=cmd_id)

        return Result(True, message=message, msg_type=msg_type, cmd_id=cmd_id)

    # seq must always go up, counted separately for each message type
    def check_seq(self, result):
        msg = result.message
        key = (msg.source, msg.type)
        if key in self.last_seq and msg.seq <= self.last_seq[key]:
            return Result(False, msg_type=result.msg_type, reason="bad_seq", detail=f"seq {msg.seq} after {self.last_seq[key]}")
        self.last_seq[key] = msg.seq
        return result

    # Updates the accepted and rejected counters
    def count(self, result):
        if result.ok:
            self.accepted += 1
        else:
            self.rejected[result.reason] = self.rejected.get(result.reason, 0) + 1
        return result
