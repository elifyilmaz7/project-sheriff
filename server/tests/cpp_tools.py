# Finds and runs the compiled C++ programs of the server module, so the Python tests can test the C++ code.
#
# Build them first (from the repository root):
#   cmake -S server -B server/build
#   cmake --build server/build
# Another build folder can be given with the SHERIFF_BUILD_DIR environment variable.

import json
import os
import subprocess
import threading
import time

import pytest

SERVER_DIR = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


def find_program(name):
    base = os.environ.get("SHERIFF_BUILD_DIR") or os.path.join(SERVER_DIR, "build")
    for folder in (base, os.path.join(base, "Release"), os.path.join(base, "Debug")):
        for file in (name, name + ".exe"):
            path = os.path.join(folder, file)
            if os.path.isfile(path):
                return path
    pytest.fail(f"{name} is not built. From the repository root run:\n"
                f"  cmake -S server -B server/build\n  cmake --build server/build", pytrace=False)


# ---------- sheriff_cli: Storage, History and Validator ----------

class Cli:
    """One sheriff_cli process. call("cmd", key=value, ...) sends one command and gives back the answer."""

    def __init__(self):
        self.proc = subprocess.Popen([find_program("sheriff_cli")], stdin=subprocess.PIPE,
                                     stdout=subprocess.PIPE, text=True, encoding="utf-8", bufsize=1)

    def call(self, cmd, check=True, **args):
        self.proc.stdin.write(json.dumps({"cmd": cmd, **args}) + "\n")
        self.proc.stdin.flush()
        line = self.proc.stdout.readline()
        if not line:
            raise RuntimeError(f"sheriff_cli stopped (exit code {self.proc.poll()})")
        answer = json.loads(line)
        if check and not answer["ok"]:
            raise RuntimeError(answer.get("error"))
        return answer

    def quit(self):
        if self.proc.poll() is None:
            try:
                self.proc.stdin.write('{"cmd": "quit"}\n')
                self.proc.stdin.close()
            except OSError:
                pass
            self.proc.wait(10)

    def kill(self):
        """Ends the process at once, like a crash: nothing is written or closed."""
        self.proc.kill()
        self.proc.wait(10)


class Store:
    """The C++ Storage (and History), driven through sheriff_cli. Same methods as the old Python Storage."""

    def __init__(self, path, **options):
        self.cli = Cli()
        self.cli.call("open", path=path, **options)

    def __enter__(self):
        return self

    def __exit__(self, *exc):
        self.cli.quit()

    # missions
    def start_mission(self, name=None):
        return self.cli.call("start_mission", **({"name": name} if name else {}))["mission_id"]

    def end_mission(self, status="DONE"):
        return self.cli.call("end_mission", status=status)["mission_id"]

    # queues
    def put_telemetry(self, msg):
        self.cli.call("put_telemetry", msg=msg)

    def put_event(self, msg):
        self.cli.call("put_event", msg=msg)

    def put_many(self, kind, msgs):
        self.cli.call("put_many", kind=kind, msgs=msgs)

    def mark_link(self, status, t=None):
        self.cli.call("mark_link", status=status, t=t)

    def flush(self, timeout_ms=10000):
        return self.cli.call("flush", timeout_ms=timeout_ms)["done"]

    def pause_writer(self, paused=True):
        self.cli.call("pause_writer", paused=paused)

    def stats(self):
        return self.cli.call("stats")["stats"]

    def stop(self):
        self.cli.call("close")

    def crash(self):
        self.cli.kill()

    # reading
    def list_missions(self):
        return self.cli.call("list")["missions"]

    def mission_summary(self, mission_id):
        return self.cli.call("summary", id=mission_id)["summary"]

    def mission_exists(self, mission_id):
        return self.cli.call("exists", id=mission_id)["exists"]

    def get(self, path):
        a = self.cli.call("get", path=path)
        return a["status"], a["body"]

    def replay(self, mission_id, speed=None, max_gap=2.0):
        """Gives (messages, seconds it took)."""
        a = self.cli.call("replay", id=mission_id, speed=speed, max_gap=max_gap)
        return a["messages"], a["took_s"]

    def replay_open(self, uri, key):
        return self.cli.call("replay_open", uri=uri, key=key)

    # what the server does with a vehicle message: validate with the C++ Validator, then store
    def ingest(self, raw):
        return self.cli.call("ingest", raw=raw if isinstance(raw, str) else json.dumps(raw))["result"]


class CppValidator:
    """The C++ Validator (part 1), driven through sheriff_cli. Same use as the old Python Validator."""

    def __init__(self):
        self.cli = Cli()

    def __enter__(self):
        return self

    def __exit__(self, *exc):
        self.cli.quit()

    @staticmethod
    def _raw(m):
        return m if isinstance(m, str) else json.dumps(m)

    def check_vehicle(self, m):
        return self.cli.call("validate_vehicle", raw=self._raw(m))["result"]

    def check_command(self, m):
        return self.cli.call("validate_command", raw=self._raw(m))["result"]

    def reset_seq(self):
        self.cli.call("reset_seq")

    def counts(self):
        a = self.cli.call("validator_counts")
        return a["accepted"], a["rejected"]


# ---------- mock_sheriff: the fake vehicle ----------

class MockProcess:
    """One mock_sheriff process. Its status and final state are read from its JSON output."""

    def __init__(self, url, *args):
        self.cmd = [find_program("mock_sheriff"), "--url", url, "--status-json", "--control-stdin",
                    *[str(a) for a in args]]
        self.final = None
        self.statuses = []
        self.started_at = None   # time.monotonic() when the vehicle clock started (about t = 0)
        self.stderr = ""

    def start(self):
        self.proc = subprocess.Popen(self.cmd, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                     stderr=subprocess.PIPE, text=True, encoding="utf-8", bufsize=1)
        self._reader = threading.Thread(target=self._read, daemon=True)
        self._reader.start()
        deadline = time.monotonic() + 5
        while self.started_at is None and time.monotonic() < deadline and self.proc.poll() is None:
            time.sleep(0.005)
        return self

    def _read(self):
        for line in self.proc.stdout:
            try:
                msg = json.loads(line)
            except ValueError:
                continue
            if "started" in msg:
                self.started_at = time.monotonic()
            elif "status" in msg:
                self.statuses.append(msg["status"])
            elif "final" in msg:
                self.final = msg["final"]

    def stop(self):
        """Asks the vehicle to quit and gives back its final state (stats, commands, running ...)."""
        if self.proc.poll() is None:
            try:
                self.proc.stdin.write("quit\n")
                self.proc.stdin.close()
            except OSError:
                pass
            try:
                self.proc.wait(10)
            except subprocess.TimeoutExpired:
                self.proc.kill()
                self.proc.wait(5)
        self._reader.join(5)
        self.stderr = self.proc.stderr.read()
        return self.final


def mock_flags(rate_hz=50, seed=1, scenario=None, auto_start=False, **kw):
    """Settings as keyword arguments -> mock_sheriff command line options, e.g. no_ack={"STOP"}."""
    out = ["--rate", rate_hz, "--seed", seed]
    if scenario:
        out += ["--scenario", ",".join(f"{p}:{s}" for p, s in scenario)]
    if auto_start:
        out.append("--auto-start")
    for k, v in kw.items():
        opt = "--" + k.replace("_", "-")
        if v is True:
            out.append(opt)
        elif isinstance(v, (set, list, tuple)):     # repeated option, e.g. --no-ack STOP --no-ack ...
            for item in sorted(v):
                out += ["--skip-seq" if k == "skip_seqs" else opt, item]
        else:
            out += [opt, v]
    return out


def run_mock(*args, timeout=10):
    """Runs mock_sheriff with these arguments and waits for it to finish: (exit code, stdout, stderr)."""
    p = subprocess.run([find_program("mock_sheriff"), *[str(a) for a in args]], capture_output=True,
                       text=True, timeout=timeout)
    return p.returncode, p.stdout, p.stderr


# ---------- sheriff_server: the real server ----------

def free_port():
    import socket
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


class ServerProcess:
    """One sheriff_server process on a free port with its own database.

    srv.get("/status") -> (HTTP status, JSON body);  srv.url("/ws/ui") -> ws://127.0.0.1:PORT/ws/ui?key=KEY
    srv.log holds the lines the server printed (for example "[CMD] sent COMMAND STOP id=5")."""

    KEY = "test-key"

    def __init__(self, db_path, throttle=1, **timing):
        self.port = free_port()
        self.db_path = str(db_path)
        self.cmd = [find_program("sheriff_server"), "--port", str(self.port), "--key", self.KEY,
                    "--db", self.db_path, "--throttle", str(throttle)]
        for k, v in timing.items():                       # link_timeout=3.0 -> --link-timeout 3.0
            self.cmd += ["--" + k.replace("_", "-"), str(v)]
        self.log = []

    def start(self):
        self.proc = subprocess.Popen(self.cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                     text=True, encoding="utf-8", errors="replace", bufsize=1)
        self._reader = threading.Thread(target=self._read, daemon=True)
        self._reader.start()
        deadline = time.monotonic() + 10
        while time.monotonic() < deadline:
            if self.proc.poll() is not None:
                raise RuntimeError("sheriff_server stopped:\n" + "".join(self.log))
            try:
                if self.get_sync("/health")[0] == 200:
                    return self
            except OSError:
                pass
            time.sleep(0.05)
        raise RuntimeError("sheriff_server did not start:\n" + "".join(self.log))

    def _read(self):
        for line in self.proc.stdout:
            self.log.append(line)

    def stop(self):
        if self.proc.poll() is None:
            self.proc.terminate()                        # Ctrl+C: the server closes the database cleanly
            try:
                self.proc.wait(10)
            except subprocess.TimeoutExpired:
                self.proc.kill()
                self.proc.wait(5)
        self._reader.join(5)

    def url(self, path, key=KEY):
        sep = "&" if "?" in path else "?"
        return f"ws://127.0.0.1:{self.port}{path}" + (f"{sep}key={key}" if key is not None else "")

    def get_sync(self, path):
        import urllib.error
        import urllib.request
        try:
            with urllib.request.urlopen(f"http://127.0.0.1:{self.port}{path}", timeout=5) as r:
                return r.status, json.loads(r.read() or b"null")
        except urllib.error.HTTPError as e:
            body = e.read()
            try:
                return e.code, json.loads(body)
            except ValueError:
                return e.code, body.decode("utf-8", "replace")

    async def get(self, path):
        import asyncio
        return await asyncio.to_thread(self.get_sync, path)

    def commands_logged(self):
        return [line.strip() for line in self.log if line.startswith("[CMD] sent")]


class TcpCutter:
    """A TCP relay between a vehicle program and the server. cut() drops the connection like a lost
    Wi-Fi link (both sides see it close); new connections go through again."""

    def __init__(self, target_port):
        self.target_port = target_port
        self.pairs = []

    async def start(self):
        import asyncio
        self.server = await asyncio.start_server(self._client, "127.0.0.1", 0)
        self.port = self.server.sockets[0].getsockname()[1]
        return self

    async def _client(self, reader, writer):
        import asyncio
        try:
            up_r, up_w = await asyncio.open_connection("127.0.0.1", self.target_port)
        except OSError:
            writer.close()
            return
        self.pairs.append((writer, up_w))

        async def pipe(r, w):
            try:
                while data := await r.read(65536):
                    w.write(data)
                    await w.drain()
            except (ConnectionError, OSError):
                pass
            finally:
                w.close()
        await asyncio.gather(pipe(reader, up_w), pipe(up_r, writer))

    def cut(self):
        for a, b in self.pairs:
            for w in (a, b):
                try:
                    w.transport.abort()
                except Exception:
                    pass
        self.pairs = []

    async def close(self):
        self.cut()
        self.server.close()
        await self.server.wait_closed()


# ---------- sheriff_vehicle: VehicleLink with the simulated onboard ----------

class VehicleProcess:
    """One sheriff_vehicle process. call("telemetry") etc. send one stdin command and give back the answer."""

    def __init__(self, *args, url=None, key=None):
        self.cmd = [find_program("sheriff_vehicle"), "--control-stdin", *[str(a) for a in args]]
        if url:
            self.cmd += ["--url", url]
        else:
            self.cmd.append("--offline")
        if key:
            self.cmd += ["--key", key]
        self.proc = subprocess.Popen(self.cmd, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                     stderr=subprocess.PIPE, text=True, encoding="utf-8", bufsize=1)
        self._lock = threading.Lock()

    def call(self, cmd, **args):
        with self._lock:
            self.proc.stdin.write(json.dumps({"cmd": cmd, **args}) + "\n")
            self.proc.stdin.flush()
            line = self.proc.stdout.readline()
        if not line:
            raise RuntimeError(f"sheriff_vehicle stopped (exit code {self.proc.poll()}): {self.proc.stderr.read()}")
        answer = json.loads(line)
        if "error" in answer:
            raise RuntimeError(answer["error"])
        return answer

    def telemetry(self):
        return self.call("telemetry")["telemetry"]

    def deliver(self, msg):
        """As if the server sent msg: gives (what the link answered, commands the onboard side executed)."""
        a = self.call("incoming", msg=msg)
        return a["replies"], a["calls"]

    def push_event(self, event, phase):
        self.call("push_event", event=event, phase=phase)

    def stop(self):
        if self.proc.poll() is None:
            try:
                self.proc.stdin.write('{"cmd": "quit"}\n')
                self.proc.stdin.close()
            except OSError:
                pass
            try:
                self.proc.wait(10)
            except subprocess.TimeoutExpired:
                self.proc.kill()
                self.proc.wait(5)
