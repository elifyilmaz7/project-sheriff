# Stand-in for the RECEIVING part of server.py, only for the SRV tests until server.py exists:
#   mock vehicle -> validator -> storage, plus a simple 3 s link monitor that marks outages.
# When server.py is ready, the server-side SRV tests use the real server instead (see test_srv.py).

import asyncio

from server.mock_sheriff import LinkClosed
from server.validator import Validator


class Pipeline:
    def __init__(self, storage, link_lost_s=3.0):
        self.storage = storage
        self.link_lost_s = link_lost_s
        self.v = Validator()
        self.accepted = []        # accepted vehicle messages, as dicts
        self.rejected = []        # (raw message, reason)
        self.link = "CONNECTED"
        self.link_changes = []    # (seconds since start, status)
        self._last_rx = None
        self._t0 = None

    def _now(self):
        return asyncio.get_running_loop().time()

    # Reads from one vehicle connection until it closes
    async def run(self, conn):
        if self._t0 is None:
            self._t0 = self._now()
        self.v.reset_seq()
        monitor = asyncio.create_task(self._monitor())
        try:
            while True:
                raw = await conn.recv()
                self._last_rx = self._now()
                r = self.v.check_vehicle(raw)
                if not r.ok:
                    self.rejected.append((raw, r.reason))
                    continue
                m = r.message
                if r.msg_type == "telemetry":
                    self.storage.put_telemetry(m)
                elif r.msg_type == "event":
                    self.storage.put_event(m)
                # link is back: marked with the time of the first FRESH message (not a resent old event)
                if self.link == "LINK_LOST" and r.msg_type in ("telemetry", "heartbeat"):
                    self._set_link("CONNECTED", m.t)
                self.accepted.append(m.model_dump(mode="json"))
        except LinkClosed:
            pass
        finally:
            monitor.cancel()

    async def _monitor(self):
        while True:
            await asyncio.sleep(0.05)
            if (self.link == "CONNECTED" and self._last_rx is not None
                    and self._now() - self._last_rx > self.link_lost_s):
                self._set_link("LINK_LOST", None)

    def _set_link(self, status, t):
        self.link = status
        self.link_changes.append((round(self._now() - self._t0, 3), status))
        self.storage.mark_link(status, t=t)

    def of_type(self, typ):
        return [m for m in self.accepted if m["type"] == typ]
