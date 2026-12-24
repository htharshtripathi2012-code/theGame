"""SSE + WebSocket broadcast hub with proper connection lifecycle management."""
import asyncio
import json
import logging
from typing import Dict, Set, Optional
from fastapi import WebSocket, WebSocketDisconnect

logger = logging.getLogger("events")


class ConnectionManager:
    def __init__(self):
        # game_id -> set of asyncio.Queue (SSE)
        self.sse_connections: Dict[str, Set[asyncio.Queue]] = {}
        # game_id -> set of WebSocket
        self.ws_connections: Dict[str, Set[WebSocket]] = {}
        self._lock = asyncio.Lock()

    async def add_sse(self, game_id: str, queue: asyncio.Queue) -> None:
        async with self._lock:
            self.sse_connections.setdefault(game_id, set()).add(queue)
        logger.debug("SSE client added", extra={"game_id": game_id})

    async def remove_sse(self, game_id: str, queue: asyncio.Queue) -> None:
        async with self._lock:
            if game_id in self.sse_connections:
                self.sse_connections[game_id].discard(queue)
                if not self.sse_connections[game_id]:
                    del self.sse_connections[game_id]
        logger.debug("SSE client removed", extra={"game_id": game_id})

    async def add_ws(self, game_id: str, ws: WebSocket) -> None:
        async with self._lock:
            self.ws_connections.setdefault(game_id, set()).add(ws)
        logger.debug("WebSocket client added", extra={"game_id": game_id})

    async def remove_ws(self, game_id: str, ws: WebSocket) -> None:
        async with self._lock:
            if game_id in self.ws_connections:
                self.ws_connections[game_id].discard(ws)
                if not self.ws_connections[game_id]:
                    del self.ws_connections[game_id]
        logger.debug("WebSocket client removed", extra={"game_id": game_id})

    async def broadcast_sse(self, game_id: str, event: str, data: dict) -> None:
        """Broadcast an SSE event to all clients of a game."""
        payload = f"event: {event}\ndata: {json.dumps(data, default=str)}\n\n"
        async with self._lock:
            queues = list(self.sse_connections.get(game_id, set()))
        disconnected = []
        for q in queues:
            try:
                q.put_nowait(payload)
            except asyncio.QueueFull:
                disconnected.append(q)
        # Clean up full queues
        if disconnected:
            async with self._lock:
                for q in disconnected:
                    self.sse_connections.get(game_id, set()).discard(q)

    async def broadcast_ws(self, game_id: str, message: dict) -> None:
        """Broadcast a JSON message to all WebSocket clients of a game."""
        text = json.dumps(message, default=str)
        async with self._lock:
            sockets = list(self.ws_connections.get(game_id, set()))
        disconnected = []
        for ws in sockets:
            try:
                await ws.send_text(text)
            except Exception:
                disconnected.append(ws)
        if disconnected:
            async with self._lock:
                for ws in disconnected:
                    self.ws_connections.get(game_id, set()).discard(ws)

    async def cleanup_game(self, game_id: str) -> None:
        """Close all connections for a game (e.g., on shutdown)."""
        async with self._lock:
            queues = list(self.sse_connections.pop(game_id, set()))
            sockets = list(self.ws_connections.pop(game_id, set()))
        for q in queues:
            try:
                q.put_nowait("event: shutdown\ndata: {}\n\n")
            except Exception:
                pass
        for ws in sockets:
            try:
                await ws.close(code=1001)
            except Exception:
                pass


manager = ConnectionManager()
