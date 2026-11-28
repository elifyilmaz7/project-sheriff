# Talks to the real server.py app in memory, without a network or a port (ASGI).
# The same FastAPI app object that uvicorn runs is called directly, so the tests check the real server code.
#
#   async with AsgiServer(app) as srv:           # runs the app's startup / shutdown (lifespan)
#       ui = await srv.ws("/ws/ui?key=...")        # a WebSocket client
#       data = await srv.get("/status")            # an HTTP GET, JSON answer
#       car = MockSheriff(url="/ws/vehicle?key=...", connector=srv.ws)

import asyncio
import json

from server.mock_sheriff import LinkClosed


class Rejected(Exception):
    """The server closed the WebSocket before accepting it (for example: bad key)."""
    def __init__(self, code):
        super().__init__(f"rejected with code {code}")
        self.code = code


def _scope(kind, url):
    path, _, query = url.partition("?")
    return {"type": kind, "asgi": {"version": "3.0"}, "http_version": "1.1", "scheme": "ws" if kind == "websocket" else "http",
            "path": path, "raw_path": path.encode(), "root_path": "", "query_string": query.encode(),
            "headers": [(b"host", b"test")], "server": ("test", 80), "client": ("127.0.0.1", 50000),
            "subprotocols": [], "state": {}}


class AsgiWebSocket:
    def __init__(self, app, url):
        self.app = app
        self.url = url
        self.to_app = asyncio.Queue()
        self.from_app = asyncio.Queue()
        self.closed = False
        self.close_code = None
        self.task = None

    async def connect(self):
        scope = _scope("websocket", self.url)
        self.task = asyncio.create_task(self.app(scope, self.to_app.get, self._from_app))
        self.task.add_done_callback(lambda t: self.from_app.put_nowait({"type": "websocket.close", "code": 1006}))
        self.to_app.put_nowait({"type": "websocket.connect"})
        first = await self.from_app.get()
        if first["type"] != "websocket.accept":
            self.closed = True
            raise Rejected(first.get("code"))
        return self

    async def _from_app(self, msg):
        self.from_app.put_nowait(msg)

    async def send(self, text):
        if self.closed:
            raise LinkClosed()
        self.to_app.put_nowait({"type": "websocket.receive", "text": text})

    async def recv(self):
        if self.closed and self.from_app.empty():
            raise LinkClosed()
        msg = await self.from_app.get()
        if msg["type"] == "websocket.send":
            return msg.get("text") if msg.get("text") is not None else msg.get("bytes")
        self.closed = True
        self.close_code = msg.get("code")
        raise LinkClosed()

    async def close(self):
        if not self.closed:
            self.closed = True
            self.to_app.put_nowait({"type": "websocket.disconnect", "code": 1000})
        if self.task:
            try:
                await asyncio.wait_for(asyncio.shield(self.task), 2.0)
            except Exception:
                pass

    # ---- helpers for tests ----

    async def send_json(self, msg):
        await self.send(json.dumps(msg))

    # Reads messages for `seconds` (stops early if the server closes)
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

    # Reads until a message matches, gives (message, seconds waited); raises TimeoutError if none
    async def wait_for(self, match, timeout):
        loop = asyncio.get_running_loop()
        start = loop.time()
        while True:
            left = timeout - (loop.time() - start)
            if left <= 0:
                raise asyncio.TimeoutError()
            m = json.loads(await asyncio.wait_for(self.recv(), left))
            if match(m):
                return m, loop.time() - start


class AsgiServer:
    def __init__(self, app):
        self.app = app
        self._to_app = asyncio.Queue()
        self._from_app = asyncio.Queue()
        self._task = None
        self.sockets = []

    async def __aenter__(self):
        scope = {"type": "lifespan", "asgi": {"version": "3.0"}, "state": {}}

        async def send(msg):
            self._from_app.put_nowait(msg)
        self._task = asyncio.create_task(self.app(scope, self._to_app.get, send))
        self._to_app.put_nowait({"type": "lifespan.startup"})
        msg = await asyncio.wait_for(self._from_app.get(), 10)
        if msg["type"] != "lifespan.startup.complete":
            raise RuntimeError(f"server startup failed: {msg}")
        return self

    async def __aexit__(self, *exc):
        for s in self.sockets:
            await s.close()
        self._to_app.put_nowait({"type": "lifespan.shutdown"})
        await asyncio.wait_for(self._from_app.get(), 10)
        await asyncio.wait_for(self._task, 10)

    # Opens a WebSocket; also usable as MockSheriff's connector
    async def ws(self, url):
        s = AsgiWebSocket(self.app, url)
        await s.connect()
        self.sockets.append(s)
        return s

    # HTTP GET; gives (status code, JSON body)
    async def get(self, url):
        scope = _scope("http", url)
        scope["method"] = "GET"
        scope["scheme"] = "http"
        out = {"status": None, "body": b""}
        sent = False

        async def receive():
            nonlocal sent
            if not sent:
                sent = True
                return {"type": "http.request", "body": b"", "more_body": False}
            await asyncio.Event().wait()   # never: the request has no more body

        async def send(msg):
            if msg["type"] == "http.response.start":
                out["status"] = msg["status"]
            elif msg["type"] == "http.response.body":
                out["body"] += msg.get("body", b"")
        await self.app(scope, receive, send)
        try:
            body = json.loads(out["body"] or b"null")
        except ValueError:
            body = out["body"].decode(errors="replace")
        return out["status"], body
