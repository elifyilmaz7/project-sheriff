# Part 4: mission history and replay endpoints ("HTTP history/replay" in the Server Module Documentation).
#
#   GET  /missions                               -> all missions, newest first
#   GET  /missions/{mission_id}                  -> summary of one mission (404 if unknown)
#   WS   /ws/replay/{mission_id}?key=...&speed=1 -> the recorded telemetry, events and link marks, in time
#                                                   order, as the original messages; closes when done.
#                                                   speed=2 twice as fast, speed=0 no waiting.
#
# server.py calls add_history_routes(app, get_storage, get_key) once.

import json

from fastapi import FastAPI, HTTPException, WebSocket, WebSocketDisconnect

REPLAY_BAD_KEY = 4003
REPLAY_NOT_FOUND = 4004


def add_history_routes(app: FastAPI, get_storage, get_key):

    @app.get("/missions")
    async def list_missions():
        return await get_storage().list_missions()

    @app.get("/missions/{mission_id}")
    async def mission_summary(mission_id: int):
        summary = await get_storage().mission_summary(mission_id)
        if summary is None:
            raise HTTPException(status_code=404, detail="mission not found")
        return summary

    @app.websocket("/ws/replay/{mission_id}")
    async def replay_ws(ws: WebSocket, mission_id: int, key: str = "", speed: float = 1.0):
        if key != get_key():
            await ws.close(code=REPLAY_BAD_KEY, reason="bad key")
            return
        storage = get_storage()
        if await storage.mission_summary(mission_id) is None:
            await ws.close(code=REPLAY_NOT_FOUND, reason="mission not found")
            return
        await ws.accept()
        messages = storage.replay(mission_id, speed=speed or None)
        try:
            async for msg in messages:
                await ws.send_text(json.dumps(msg))
            await ws.close(code=1000, reason="replay finished")
        except (WebSocketDisconnect, RuntimeError):
            pass   # the viewer left early
        finally:
            await messages.aclose()   # closes the database cursor
