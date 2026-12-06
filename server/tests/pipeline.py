# Stand-in for the RECEIVING part of the server, only for the SRV tests:
#   C++ fake vehicle (mock_sheriff) -> C++ Validator -> C++ Storage (both through sheriff_cli),
#   plus a simple 3 s link monitor that marks outages.
# The server-side SRV tests (test_srv_server.py) use the real server instead.

import asyncio
import json

from server.tests.ws_server import LinkClosed


class Pipeline:
    def __init__(self, store, link_lost_s=3.0):
        self.store = store                 # cpp_tools.Store
        self.link_lost_s = link_lost_s
        self.accepted = []        # accepted vehicle messages, as dicts
        self.rejected = []        # (raw message, reason)
        self.link = "CONNECTED"
        self.link_changes = []    # (seconds since start, status)
        self._last_rx = None
        self._t0 = None
        self._first = True

    def _now(self):
        return asyncio.get_running_loop().time()

    # Reads from one vehicle connection until it closes
    async def run(self, conn):
        if self._t0 is None:
            self._t0 = self._now()
        if not self._first:
            self.store.cli.call("reset_seq")   # the vehicle reconnected: its seq may start again
        self._first = False
        monitor = asyncio.create_task(self._monitor())
        try:
            while True:
                raw = await conn.recv()
                self._last_rx = self._now()
                r = self.store.ingest(raw)          # validate, then store telemetry and events
                if not r["ok"]:
                    self.rejected.append((raw, r["reason"]))
                    continue
                m = json.loads(raw)
                # link is back: marked with the time of the first FRESH message (not a resent old event)
                if self.link == "LINK_LOST" and r["msg_type"] in ("telemetry", "heartbeat"):
                    self._set_link("CONNECTED", m["t"])
                self.accepted.append(m)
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
        self.store.mark_link(status, t=t)

    def of_type(self, typ):
        return [m for m in self.accepted if m["type"] == typ]
