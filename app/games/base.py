"""Abstract base class for all game engines with database persistence support."""
from abc import ABC, abstractmethod
from typing import Dict, Any, Optional, List
from datetime import datetime
from uuid import UUID
from app.events import manager
from app.logging_config import get_logger

logger = get_logger("games")


class BaseGame(ABC):
    def __init__(self, game_id: UUID, config: dict = None):
        self.game_id = game_id
        self.config = config or {}
        self.players: Dict[str, dict] = {}  # player_id -> {nickname, active, token, score, state}
        self.started_at: Optional[datetime] = None
        self.finished_at: Optional[datetime] = None
        self.winner_limit = 5
        self._dirty = False  # flag to persist state to DB

    @abstractmethod
    async def start(self) -> dict:
        ...

    @abstractmethod
    async def stop(self) -> dict:
        ...

    @abstractmethod
    async def get_public_state(self) -> dict:
        ...

    @abstractmethod
    async def get_admin_state(self) -> dict:
        ...

    @abstractmethod
    async def handle_player_action(self, player_id: str, action: str, data: dict) -> dict:
        ...

    @abstractmethod
    async def handle_admin_action(self, action: str, data: dict) -> dict:
        ...

    def _channel_id(self) -> str:
        """SSE/WebSocket clients subscribe by the game's 3-digit pin."""
        return str(self.config.get("pin") or self.game_id)

    async def broadcast(self, event: str, data: dict):
        await manager.broadcast_sse(self._channel_id(), event, data)

    def add_player(self, player_id: str, nickname: str, token: str = ""):
        self.players[player_id] = {
            "nickname": nickname,
            "score": 0,
            "active": True,
            "token": token,
            "joined_at": datetime.utcnow().isoformat(),
        }
        self._dirty = True

    def remove_player(self, player_id: str):
        self.players.pop(player_id, None)
        self._dirty = True

    def resolve_token(self, token: str) -> Optional[str]:
        """Map a player session token back to a player id."""
        for pid, player in self.players.items():
            if player.get("token") == token:
                return pid
        return None

    async def join_player(self, player_id: str, nickname: str, token: str = "") -> dict:
        """Default join implementation. Override in subclasses that need special handling."""
        if player_id in self.players:
            self.players[player_id]["active"] = True
            self.players[player_id]["nickname"] = nickname
            if token:
                self.players[player_id]["token"] = token
        else:
            self.add_player(player_id, nickname, token)
        self.set_dirty()
        await self.broadcast("admin-state", await self.get_admin_state())
        return {"id": player_id, "nickname": nickname}

    def set_dirty(self):
        self._dirty = True

    def is_dirty(self) -> bool:
        return self._dirty

    def mark_clean(self):
        self._dirty = False
