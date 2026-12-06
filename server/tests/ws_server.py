# A small WebSocket server and client for the tests, written only with the Python standard library.
# Server: the C++ vehicle programs (mock_sheriff, sheriff_vehicle) connect to it like they would connect
# to the real server; the test reads what the vehicle sends and sends it commands.
#
#   srv = WsServer(); await srv.start()
#   url = srv.url("/ws/vehicle?key=k")
#   conn = await srv.accept()            # the vehicle connected
#   msgs = await conn.read_for(1.0)      # JSON messages received in 1 s
#   await conn.send_json({...})
#
# Client: the tests connect to the C++ server (sheriff_server) like the UI or the digital twin.
#   ui = await connect("ws://127.0.0.1:8000/ws/ui?key=k")     # raises Rejected if the server says no

import asyncio
import base64
import hashlib
import json
import os
import struct

GUID = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11"


class LinkClosed(Exception):
    pass


class Rejected(Exception):
    """The server did not accept the WebSocket connection (HTTP status instead of 101)."""

    def __init__(self, status):
        super().__init__(f"connection rejected with HTTP {status}")
        self.status = status


class WsConn:
    def __init__(self, reader, writer, path, client=False):
        self.reader = reader
        self.writer = writer
        self.path = path
        self.client = client          # a client must mask every frame it sends
        self.closed = False
        self.close_code = None
        self.inbox = asyncio.Queue()
        self.task = asyncio.create_task(self._read_frames())

    async def _read_frames(self):
        parts = []
        try:
            while True:
                head = await self.reader.readexactly(2)
                fin, opcode = head[0] & 0x80, head[0] & 0x0F
                masked, length = head[1] & 0x80, head[1] & 0x7F
                if length == 126:
                    length = struct.unpack("!H", await self.reader.readexactly(2))[0]
                elif length == 127:
                    length = struct.unpack("!Q", await self.reader.readexactly(8))[0]
                mask = await self.reader.readexactly(4) if masked else b"\0\0\0\0"
                data = bytearray(await self.reader.readexactly(length))
                for i in range(len(data)):
                    data[i] ^= mask[i % 4]
                if opcode == 0x8:                                   # close
                    self.close_code = struct.unpack("!H", data[:2])[0] if len(data) >= 2 else 1005
                    await self._send_frame(0x8, bytes(data[:2]))
                    break
                if opcode == 0x9:                                   # ping -> pong
                    await self._send_frame(0xA, bytes(data))
                    continue
                if opcode == 0xA:
                    continue
                parts.append(bytes(data))
                if fin:
                    self.inbox.put_nowait(b"".join(parts).decode("utf-8"))
                    parts = []
        except (asyncio.IncompleteReadError, ConnectionError, OSError):
            pass
        finally:
            self.closed = True
            self.inbox.put_nowait(None)
            self.writer.close()

    async def _send_frame(self, opcode, payload):
        n = len(payload)
        if n < 126:
            head = struct.pack("!BB", 0x80 | opcode, n)
        elif n < 65536:
            head = struct.pack("!BBH", 0x80 | opcode, 126, n)
        else:
            head = struct.pack("!BBQ", 0x80 | opcode, 127, n)
        if self.client:
            mask = os.urandom(4)
            head = bytes([head[0], head[1] | 0x80]) + head[2:] + mask
            payload = bytes(b ^ mask[i % 4] for i, b in enumerate(payload))
        self.writer.write(head + payload)
        await self.writer.drain()

    async def send(self, text):
        if self.closed:
            raise LinkClosed()
        try:
            await self._send_frame(0x1, text.encode("utf-8"))
        except (ConnectionError, OSError):
            raise LinkClosed()

    async def send_json(self, msg):
        await self.send(json.dumps(msg))

    async def recv(self):
        item = await self.inbox.get()
        if item is None:
            self.inbox.put_nowait(None)   # keep saying "closed"
            raise LinkClosed()
        return item

    async def close(self, code=1000):
        if not self.closed:
            try:
                await self._send_frame(0x8, struct.pack("!H", code))
            except (ConnectionError, OSError):
                pass
            self.writer.close()
        try:
            await asyncio.wait_for(self.task, 2)
        except (asyncio.TimeoutError, asyncio.CancelledError):
            self.task.cancel()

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


class WsServer:
    def __init__(self):
        self.accepted = asyncio.Queue()
        self.conns = []
        self.server = None
        self.port = None

    async def start(self, port=0):
        self.server = await asyncio.start_server(self._handshake, "127.0.0.1", port)
        self.port = self.server.sockets[0].getsockname()[1]
        return self

    def url(self, path="/ws/vehicle?key=test-key"):
        return f"ws://127.0.0.1:{self.port}{path}"

    async def _handshake(self, reader, writer):
        try:
            request = (await reader.readuntil(b"\r\n\r\n")).decode("latin-1")
        except (asyncio.IncompleteReadError, asyncio.LimitOverrunError, ConnectionError):
            writer.close()
            return
        lines = request.split("\r\n")
        path = lines[0].split(" ")[1] if len(lines[0].split(" ")) > 1 else "/"
        headers = {k.strip().lower(): v.strip() for k, _, v in (l.partition(":") for l in lines[1:] if ":" in l)}
        key = headers.get("sec-websocket-key", "")
        accept = base64.b64encode(hashlib.sha1((key + GUID).encode()).digest()).decode()
        writer.write(("HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                      f"Sec-WebSocket-Accept: {accept}\r\n\r\n").encode())
        await writer.drain()
        conn = WsConn(reader, writer, path)
        self.conns.append(conn)
        self.accepted.put_nowait(conn)

    async def accept(self, timeout=5.0):
        return await asyncio.wait_for(self.accepted.get(), timeout)

    async def close(self):
        for c in self.conns:
            await c.close()
        if self.server:
            self.server.close()
            await self.server.wait_closed()


async def connect(url, timeout=5.0):
    """Opens a WebSocket connection as a client. Raises Rejected(status) if the server refuses it."""
    rest = url.split("://", 1)[1]
    hostport, _, path = rest.partition("/")
    host, _, port = hostport.partition(":")
    reader, writer = await asyncio.wait_for(asyncio.open_connection(host, int(port or 80)), timeout)
    key = base64.b64encode(os.urandom(16)).decode()
    writer.write((f"GET /{path} HTTP/1.1\r\nHost: {hostport}\r\nUpgrade: websocket\r\n"
                  f"Connection: Upgrade\r\nSec-WebSocket-Key: {key}\r\n"
                  "Sec-WebSocket-Version: 13\r\n\r\n").encode())
    await writer.drain()
    try:
        head = (await asyncio.wait_for(reader.readuntil(b"\r\n\r\n"), timeout)).decode("latin-1")
    except (asyncio.IncompleteReadError, ConnectionError):
        writer.close()
        raise Rejected(None)
    status = int(head.split(" ")[1])
    if status != 101:
        writer.close()
        raise Rejected(status)
    return WsConn(reader, writer, "/" + path, client=True)
