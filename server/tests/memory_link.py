# In-memory connection used instead of a real WebSocket in tests (no network, no server needed).
# MemoryServer.connect is given to MockSheriff as its connector; the test reads and writes the server side.

import asyncio
import json

from server.mock_sheriff import LinkClosed

_CLOSED = object()


class MemoryConn:
    def __init__(self):
        self.inbox = asyncio.Queue()
        self.peer = None
        self.closed = False

    async def send(self, text):
        if self.closed:
            raise LinkClosed()
        self.peer.inbox.put_nowait(text)

    async def recv(self):
        item = await self.inbox.get()
        if item is _CLOSED:
            raise LinkClosed()
        return item

    async def close(self):
        for c in (self, self.peer):
            if not c.closed:
                c.closed = True
                c.inbox.put_nowait(_CLOSED)

    # Test helpers for the server side
    async def send_json(self, msg):
        await self.send(json.dumps(msg))

    # Reads messages for `seconds` (or until the link closes)
    async def read_for(self, seconds):
        out = []
        loop = asyncio.get_running_loop()
        end = loop.time() + seconds
        while (left := end - loop.time()) > 0:
            try:
                raw = await asyncio.wait_for(self.recv(), left)
            except (asyncio.TimeoutError, LinkClosed):
                break
            out.append(json.loads(raw))
        return out


class MemoryServer:
    def __init__(self):
        self.accepted = asyncio.Queue()
        self.conns = []

    async def connect(self, url):
        car, srv = MemoryConn(), MemoryConn()
        car.peer, srv.peer = srv, car
        self.conns.append(srv)
        self.accepted.put_nowait(srv)
        return car

    # Waits for the next vehicle connection
    async def accept(self, timeout=2.0):
        return await asyncio.wait_for(self.accepted.get(), timeout)
