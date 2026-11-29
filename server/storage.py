# Saves missions, telemetry and events to SQLite, gives mission summaries and replays old missions
#
# Writing goes through two queues so the server loop never waits for the disk:
#   - telemetry queue has a size limit, when it is full the OLDEST telemetry is dropped
#   - event queue has no limit, events are never dropped
# A background task writes the queues to the database in batches.

import asyncio
import json
import time
from collections import deque

import aiosqlite
import pandas as pd
from pydantic import BaseModel

SCHEMA = """
CREATE TABLE IF NOT EXISTS missions (
    id          INTEGER PRIMARY KEY AUTOINCREMENT,
    name        TEXT,
    started_at  REAL NOT NULL,          -- server clock (time.time())
    ended_at    REAL,
    status      TEXT NOT NULL,          -- RUNNING, DONE, STOPPED, INTERRUPTED ...
    dropped_tel INTEGER NOT NULL DEFAULT 0
);
CREATE TABLE IF NOT EXISTS telemetry (
    mission_id  INTEGER NOT NULL,
    recv_ts     REAL NOT NULL,          -- when the server got it
    source      TEXT,
    seq         INTEGER,
    t           REAL,                   -- vehicle time from the message
    phase       TEXT,
    payload     TEXT NOT NULL           -- full message as JSON
);
CREATE TABLE IF NOT EXISTS events (
    id          INTEGER PRIMARY KEY AUTOINCREMENT,
    mission_id  INTEGER,                -- NULL if no mission was running
    recv_ts     REAL NOT NULL,
    source      TEXT,
    seq         INTEGER,
    t           REAL,
    event       TEXT,
    phase       TEXT,
    payload     TEXT NOT NULL
);
CREATE INDEX IF NOT EXISTS idx_tel_mission ON telemetry(mission_id, t);
CREATE INDEX IF NOT EXISTS idx_evt_mission ON events(mission_id, t);
"""

GAP_S = 1.0   # telemetry gap longer than this (seconds of vehicle time) is an outage, not phase time


# Turns a pydantic message or a dict into a plain dict
def to_dict(msg):
    if isinstance(msg, BaseModel):
        return msg.model_dump(mode="json")
    return dict(msg)


class Storage:
    # tel_max: telemetry queue size, batch: max telemetry rows per write, flush_s: write period
    def __init__(self, path="sheriff.db", tel_max=5000, batch=500, flush_s=0.1):
        self.path = path
        self.tel_max = tel_max
        self.batch = batch
        self.flush_s = flush_s

        self.db = None
        self.mission_id = None      # running mission, None if there is none
        self.tel_q = deque(maxlen=tel_max)
        self.evt_q = deque()
        self.dropped_tel = 0        # dropped in the running mission
        self.ignored_tel = 0        # telemetry that came when no mission was running
        self.write_errors = 0
        self.last_t = None          # newest vehicle time seen, used to place link outage marks
        self.outage_open = False    # LINK_LOST marked, CONNECTED not yet

        self._wake = asyncio.Event()
        self._lock = asyncio.Lock()
        self._task = None
        self._closing = False

    # ---------- start / stop ----------

    # Opens the database, creates tables and starts the writer task
    async def start(self):
        self.db = await aiosqlite.connect(self.path)
        self.db.row_factory = aiosqlite.Row
        await self.db.execute("PRAGMA journal_mode=WAL")
        await self.db.execute("PRAGMA synchronous=NORMAL")
        await self.db.executescript(SCHEMA)
        # a mission still RUNNING here means the server crashed last time
        await self.db.execute(
            "UPDATE missions SET status='INTERRUPTED', ended_at=? WHERE status='RUNNING'", (time.time(),))
        await self.db.commit()
        self._closing = False
        self._task = asyncio.create_task(self._writer())

    # Writes everything left in the queues, then closes the database
    async def stop(self):
        if self.mission_id is not None:
            await self.end_mission("INTERRUPTED")
        self._closing = True
        self._wake.set()
        if self._task:
            await self._task
        await self.flush()
        await self.db.close()
        self.db = None

    # ---------- missions ----------

    # Starts a new mission and returns its id
    async def start_mission(self, name=None):
        if self.mission_id is not None:
            raise RuntimeError(f"mission {self.mission_id} is still running")
        cur = await self.db.execute(
            "INSERT INTO missions (name, started_at, status) VALUES (?, ?, 'RUNNING')", (name, time.time()))
        await self.db.commit()
        self.mission_id = cur.lastrowid
        self.dropped_tel = 0
        self.last_t = None
        return self.mission_id

    # Ends the running mission; waits until all its data is written
    async def end_mission(self, status="DONE"):
        if self.mission_id is None:
            return None
        mid = self.mission_id
        self.mission_id = None
        await self.flush()
        await self.db.execute(
            "UPDATE missions SET ended_at=?, status=?, dropped_tel=? WHERE id=?",
            (time.time(), status, self.dropped_tel, mid))
        await self.db.commit()
        return mid

    # ---------- putting messages in the queues (never blocks) ----------

    # Queues a telemetry message; dropped if no mission is running
    def put_telemetry(self, msg):
        if self.mission_id is None:
            self.ignored_tel += 1
            return
        m = to_dict(msg)
        self._note_t(m)
        if len(self.tel_q) == self.tel_max:
            self.dropped_tel += 1   # deque drops the oldest one by itself
        self.tel_q.append((self.mission_id, time.time(), m.get("source"), m.get("seq"),
                           m.get("t"), m.get("phase"), json.dumps(m)))
        if len(self.tel_q) >= self.batch:
            self._wake.set()

    # Queues an event; events are always kept, even with no mission running
    def put_event(self, msg):
        m = to_dict(msg)
        self._note_t(m)
        self.evt_q.append((self.mission_id, time.time(), m.get("source"), m.get("seq"),
                           m.get("t"), m.get("event"), m.get("phase"), json.dumps(m)))
        self._wake.set()

    # Marks a link outage in the database (document 4.3: "the outage is marked in the database").
    # Call with "LINK_LOST" when the link monitor fires and "CONNECTED" when data comes back.
    # Stored in the events table with source "server"; replay gives it back as a normal "link" message.
    # t: vehicle time of the mark; default is the last vehicle time seen (for CONNECTED, call it
    # after putting the first new message so its time is used).
    # Safe to call more than once: a second LINK_LOST during the same outage (or CONNECTED with no
    # outage) is ignored. outage_open tells the server whether a CONNECTED mark is still due.
    def mark_link(self, status, t=None, loss_rate=0.0, rtt_ms=None):
        if status not in ("LINK_LOST", "CONNECTED"):
            raise ValueError(f"unknown link status {status}")
        if (status == "LINK_LOST") == self.outage_open:
            return
        self.outage_open = status == "LINK_LOST"
        msg = {"type": "link", "status": status, "loss_rate": loss_rate, "rtt_ms": rtt_ms}
        name = "LINK_LOST" if status == "LINK_LOST" else "LINK_RESTORED"
        self.evt_q.append((self.mission_id, time.time(), "server", None,
                           self.last_t if t is None else t, name, None, json.dumps(msg)))
        self._wake.set()

    # Remembers the newest vehicle time
    def _note_t(self, m):
        t = m.get("t")
        if isinstance(t, (int, float)) and (self.last_t is None or t > self.last_t):
            self.last_t = t

    # Writes everything that is in the queues right now
    async def flush(self):
        while self.tel_q or self.evt_q:
            await self._write_batch(limit=None)

    # ---------- writer ----------

    # Background task: wakes up every flush_s (or when woken) and writes a batch
    async def _writer(self):
        while not self._closing:
            try:
                await asyncio.wait_for(self._wake.wait(), self.flush_s)
            except asyncio.TimeoutError:
                pass
            self._wake.clear()
            try:
                await self._write_batch(limit=self.batch)
                # under load: keep writing full batches until the queue is small again
                while len(self.tel_q) >= self.batch and not self._closing:
                    await self._write_batch(limit=self.batch)
            except Exception:
                self.write_errors += 1   # keep going, events were put back in _write_batch

    # Takes all events and up to `limit` telemetry rows and writes them in one transaction
    async def _write_batch(self, limit):
        async with self._lock:
            evts = [self.evt_q.popleft() for _ in range(len(self.evt_q))]
            n = len(self.tel_q) if limit is None else min(limit, len(self.tel_q))
            tels = [self.tel_q.popleft() for _ in range(n)]
            if not evts and not tels:
                return
            try:
                if evts:
                    await self.db.executemany(
                        "INSERT INTO events (mission_id, recv_ts, source, seq, t, event, phase, payload)"
                        " VALUES (?, ?, ?, ?, ?, ?, ?, ?)", evts)
                if tels:
                    await self.db.executemany(
                        "INSERT INTO telemetry (mission_id, recv_ts, source, seq, t, phase, payload)"
                        " VALUES (?, ?, ?, ?, ?, ?, ?)", tels)
                await self.db.commit()
            except Exception:
                await self.db.rollback()
                self.evt_q.extendleft(reversed(evts))   # events must not be lost, try again later
                raise

    # Numbers the server can show or log
    def stats(self):
        return {"mission_id": self.mission_id, "tel_queue": len(self.tel_q), "evt_queue": len(self.evt_q),
                "dropped_tel": self.dropped_tel, "ignored_tel": self.ignored_tel,
                "write_errors": self.write_errors}

    # ---------- reading ----------

    # All missions, newest first
    async def list_missions(self):
        cur = await self.db.execute(
            "SELECT m.*, (SELECT COUNT(*) FROM telemetry WHERE mission_id=m.id) AS telemetry_count,"
            " (SELECT COUNT(*) FROM events WHERE mission_id=m.id) AS event_count"
            " FROM missions m ORDER BY m.id DESC")
        rows = await cur.fetchall()
        return [dict(r) for r in rows]

    # True if a mission with this id is in the database
    async def mission_exists(self, mission_id):
        cur = await self.db.execute("SELECT 1 FROM missions WHERE id=?", (mission_id,))
        return await cur.fetchone() is not None

    # Summary of one mission: duration, loss, time per phase, event counts, battery
    async def mission_summary(self, mission_id):
        cur = await self.db.execute("SELECT * FROM missions WHERE id=?", (mission_id,))
        mission = await cur.fetchone()
        if mission is None:
            return None
        mission = dict(mission)
        end = mission["ended_at"] or time.time()
        summary = {
            "mission_id": mission_id,
            "name": mission["name"],
            "status": mission["status"],
            "started_at": mission["started_at"],
            "ended_at": mission["ended_at"],
            "duration_s": round(end - mission["started_at"], 3),
            "dropped_by_storage": mission["dropped_tel"],
        }

        cur = await self.db.execute(
            "SELECT rowid AS rid, seq, t, phase, payload FROM telemetry WHERE mission_id=? ORDER BY rowid",
            (mission_id,))
        tel = pd.DataFrame([dict(r) for r in await cur.fetchall()],
                           columns=["rid", "seq", "t", "phase", "payload"])
        summary.update(self._telemetry_summary(tel, mission["dropped_tel"]))

        cur = await self.db.execute(
            "SELECT source, event, t FROM events WHERE mission_id=? ORDER BY t, id", (mission_id,))
        evts = [dict(r) for r in await cur.fetchall()]
        summary.update(self._event_summary(evts, tel["t"].min() if not tel.empty else None,
                                           tel["t"].max() if not tel.empty else None))
        return summary

    # Event part of the summary: counts, capture time, target losses, link outages
    @staticmethod
    def _event_summary(evts, first_t, last_t):
        vehicle = [e for e in evts if e["source"] != "server"]
        counts = {}
        for e in vehicle:
            counts[e["event"]] = counts.get(e["event"], 0) + 1

        def first(name):
            return next((e["t"] for e in vehicle if e["event"] == name and e["t"] is not None), None)
        found_t, capture_t = first("TARGET_FOUND"), first("CAPTURE_LOGGED")
        start_t = first_t if first_t is not None else (vehicle[0]["t"] if vehicle else None)

        # link outages: from each LINK_LOST to the next LINK_RESTORED (or the end of the data)
        outages, lost_at = [], None
        for e in evts:
            if e["source"] != "server":
                continue
            if e["event"] == "LINK_LOST" and lost_at is None:
                lost_at = e["t"]
            elif e["event"] == "LINK_RESTORED" and lost_at is not None:
                outages.append((lost_at, e["t"]))
                lost_at = None
        if lost_at is not None:
            outages.append((lost_at, last_t))

        def span(a, b):
            return round(float(b - a), 3) if a is not None and b is not None else None
        return {
            "events": counts,
            "captures": counts.get("CAPTURE_LOGGED", 0),
            "target_losses": counts.get("TARGET_LOST", 0),
            "capture_time_s": span(start_t, capture_t),        # mission start -> capture
            "pursuit_to_capture_s": span(found_t, capture_t),  # first TARGET_FOUND -> capture
            "link_outages": len(outages),
            "link_outage_s": round(sum(span(a, b) or 0.0 for a, b in outages), 3),
        }

    # Telemetry part of the summary, done with pandas
    @staticmethod
    def _telemetry_summary(tel, dropped):
        out = {"telemetry_count": len(tel)}
        if tel.empty:
            out.update(rate_hz=0.0, missing_seq=0, reconnects=0, link_loss_rate=0.0,
                       phase_time_s={}, final_phase=None, battery_v={})
            return out

        # seq gaps in arrival order; seq going down means the vehicle reconnected and started again
        d = tel["seq"].diff().dropna()
        missing = int((d[d > 1] - 1).sum())
        reconnects = int((d <= 0).sum())
        # storage drops also leave gaps, take them out to get the loss on the link
        link_missing = max(0, missing - dropped)
        expected = len(tel) + missing
        out["missing_seq"] = missing
        out["reconnects"] = reconnects
        out["link_loss_rate"] = round(link_missing / expected, 4) if expected else 0.0

        # time in each phase: each row lasts until the next row (by vehicle time).
        # Gaps longer than GAP_S (link outages) are not counted: no invented data.
        by_t = tel.sort_values(["t", "rid"])
        dt = by_t["t"].shift(-1) - by_t["t"]
        dt = dt.where(dt <= GAP_S, 0.0)
        out["phase_time_s"] = {p: round(float(v), 3) for p, v in dt.groupby(by_t["phase"]).sum().items()}

        covered = float(dt.sum())
        out["rate_hz"] = round((len(tel) - 1) / covered, 2) if covered > 0 else 0.0
        out["final_phase"] = str(by_t["phase"].iloc[-1])

        battery = by_t["payload"].map(lambda p: json.loads(p).get("battery_v")).astype(float)
        out["battery_v"] = {"start": float(battery.iloc[0]), "end": float(battery.iloc[-1]),
                            "min": float(battery.min())}
        return out

    # Gives back the mission's telemetry and events in time order, as the original messages.
    # speed=1 is real time, speed=2 twice as fast, speed=None no waiting.
    # max_gap limits how long we wait for a single gap (seconds of replay time).
    async def replay(self, mission_id, speed=1.0, max_gap=2.0):
        cur = await self.db.execute(
            "SELECT t, kind, payload FROM ("
            "  SELECT t, 0 AS kind, rowid AS rid, payload FROM telemetry WHERE mission_id=?"
            "  UNION ALL"
            "  SELECT t, 1 AS kind, id AS rid, payload FROM events WHERE mission_id=?"
            ") ORDER BY t, kind, rid", (mission_id, mission_id))
        # Each message is due at (start + replay time so far). Waiting for that moment instead of
        # sleeping each gap means a late wake-up (Windows timers are ~16 ms) is caught up, not added up.
        prev_t = None
        start = None
        due = 0.0
        try:
            async for row in cur:
                t = row["t"]
                if speed and t is not None:
                    if prev_t is None:
                        start = time.monotonic()
                    else:
                        step = max((t - prev_t) / speed, 0.0)
                        if max_gap is not None:
                            step = min(step, max_gap)
                        due += step
                        delay = start + due - time.monotonic()
                        if delay > 0:
                            await asyncio.sleep(delay)
                    prev_t = t
                yield json.loads(row["payload"])
        finally:
            await cur.close()
