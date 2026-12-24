"""Whack-a-mole game engine — production grade.
12x12 grid (144 holes). Players click moles as fast as they can.
- Each click: 1 point.
- First player to click a specific mole: 3 points (bonus).
- Round length: 60 minutes (configurable).
- TV shows only the round winner (not a full scoreboard).
"""
import random
import asyncio
from typing import Dict, Any, Optional, List
from datetime import datetime, timedelta, timezone
from uuid import UUID
from app.games.base import BaseGame
from app.events import manager
from app.logging_config import get_logger

logger = get_logger("games.whackamole")

GRID_SIZE = 12
NUM_HOLES = GRID_SIZE * GRID_SIZE  # 144
DEFAULT_ROUND_DURATION_SECONDS = 60 * 60  # 60 minutes
DEFAULT_MOLE_DURATION_SECONDS = 3.0
MOLE_SPAWN_GAP_MIN = 0.5
MOLE_SPAWN_GAP_MAX = 1.5


class WhackAMoleGame(BaseGame):
    def __init__(self, game_id: UUID, config: dict = None):
        super().__init__(game_id, config)
        self.round_duration: int = int(config.get("round_duration_seconds", DEFAULT_ROUND_DURATION_SECONDS)) if config else DEFAULT_ROUND_DURATION_SECONDS
        self.mole_duration_seconds: float = float(config.get("mole_duration_seconds", DEFAULT_MOLE_DURATION_SECONDS)) if config else DEFAULT_MOLE_DURATION_SECONDS

        # TV
        self.tv_font_size: int = int(config.get("tv_font_size", 256)) if config else 256

        # Round state
        self.round_active: bool = False
        self.round_started_at: Optional[datetime] = None
        self.round_ends_at: Optional[datetime] = None

        # Current active mole
        self.active_mole_hole: Optional[int] = None
        self.active_mole_claimed_by: Optional[str] = None

        # Player scores: player_id -> {nickname, score, first_hits, total_whacks}
        self.player_stats: Dict[str, dict] = {}

        # Tasks
        self._spawn_task: Optional[asyncio.Task] = None
        self._timer_task: Optional[asyncio.Task] = None

    # -------- lifecycle --------

    async def start(self) -> dict:
        if self.round_active:
            logger.warning("Whack-a-mole start called but round already active", extra={"game_id": str(self.game_id)})
            return await self.get_admin_state()

        self.round_active = True
        now = datetime.now(timezone.utc)
        self.round_started_at = now
        self.round_ends_at = now + timedelta(seconds=self.round_duration)

        self.player_stats = {}
        for pid, p in self.players.items():
            self.player_stats[pid] = {
                "nickname": p["nickname"],
                "score": 0,
                "first_hits": 0,
                "total_whacks": 0,
            }

        self.active_mole_hole = None
        self.active_mole_claimed_by = None

        self._spawn_task = asyncio.create_task(self._mole_loop())
        self._timer_task = asyncio.create_task(self._round_timer())

        self.set_dirty()
        await self.broadcast("state", await self.get_public_state())
        await self.broadcast("admin-state", await self.get_admin_state())
        logger.info("Whack-a-mole round started", extra={"game_id": str(self.game_id)})
        return await self.get_admin_state()

    async def stop(self) -> dict:
        if not self.round_active:
            return await self.get_admin_state()

        self.round_active = False
        if self._spawn_task:
            self._spawn_task.cancel()
            self._spawn_task = None
        if self._timer_task:
            self._timer_task.cancel()
            self._timer_task = None
        self.active_mole_hole = None
        self.active_mole_claimed_by = None
        self.finished_at = datetime.now(timezone.utc)

        self.set_dirty()
        await self.broadcast("state", await self.get_public_state())
        await self.broadcast("admin-state", await self.get_admin_state())
        logger.info("Whack-a-mole round stopped", extra={"game_id": str(self.game_id)})
        return await self.get_admin_state()

    async def _round_timer(self):
        """Auto-stop the round when duration expires."""
        try:
            await asyncio.sleep(self.round_duration)
            if self.round_active:
                await self.stop()
        except asyncio.CancelledError:
            pass

    async def _mole_loop(self):
        """Continuously spawn moles until round ends."""
        try:
            while self.round_active:
                # Gap between moles
                gap = random.uniform(MOLE_SPAWN_GAP_MIN, MOLE_SPAWN_GAP_MAX)
                try:
                    await asyncio.wait_for(
                        asyncio.sleep(gap),
                        timeout=gap + 0.5,
                    )
                except asyncio.TimeoutError:
                    pass

                if not self.round_active:
                    break

                # Check if round expired
                now = datetime.now(timezone.utc)
                if self.round_ends_at and now >= self.round_ends_at:
                    await self.stop()
                    break

                # Spawn mole
                self.active_mole_hole = random.randint(0, NUM_HOLES - 1)
                self.active_mole_claimed_by = None

                await self.broadcast("mole-spawn", {
                    "hole": self.active_mole_hole,
                    "game_id": str(self.game_id),
                })

                # Wait for mole duration or until claimed
                try:
                    await asyncio.wait_for(
                        self._wait_for_claim_or_timeout(),
                        timeout=self.mole_duration_seconds + 0.5,
                    )
                except asyncio.TimeoutError:
                    pass

                # Mole despawns
                hole_that_despawned = self.active_mole_hole
                self.active_mole_hole = None
                self.active_mole_claimed_by = None

                await self.broadcast("mole-despawn", {"hole": hole_that_despawned})

        except asyncio.CancelledError:
            pass

    async def _wait_for_claim_or_timeout(self):
        """Wait until the mole is claimed or the round ends."""
        while self.round_active and self.active_mole_hole is not None and self.active_mole_claimed_by is None:
            await asyncio.sleep(0.05)

    # -------- state --------

    async def get_public_state(self) -> dict:
        now = datetime.now(timezone.utc)
        end_ts = self.round_ends_at if self.round_ends_at else now
        remaining = max(0, int((end_ts - now).total_seconds()))

        winner = None
        if self.player_stats:
            best = max(self.player_stats.items(), key=lambda kv: kv[1]["score"])
            winner = {"nickname": best[1]["nickname"], "score": best[1]["score"]}

        return {
            "game_id": str(self.game_id),
            "type": "whackamole",
            "round_active": self.round_active,
            "time_remaining": remaining,
            "round_duration": self.round_duration,
            "active_mole_hole": self.active_mole_hole,
            "grid_size": GRID_SIZE,
            "num_holes": NUM_HOLES,
            "winner": winner,
            "game_over": not self.round_active,
        }

    async def get_admin_state(self) -> dict:
        now = datetime.now(timezone.utc)
        end_ts = self.round_ends_at if self.round_ends_at else now
        remaining = max(0, int((end_ts - now).total_seconds()))

        players_sorted = sorted(
            (
                (
                    pid,
                    self.player_stats.get(
                        pid,
                        {"nickname": p["nickname"], "score": 0, "first_hits": 0, "total_whacks": 0},
                    ),
                )
                for pid, p in self.players.items()
            ),
            key=lambda kv: kv[1]["score"],
            reverse=True,
        )

        return {
            "game_id": str(self.game_id),
            "type": "whackamole",
            "round_active": self.round_active,
            "time_remaining": remaining,
            "round_duration": self.round_duration,
            "active_mole_hole": self.active_mole_hole,
            "grid_size": GRID_SIZE,
            "num_holes": NUM_HOLES,
            "players": [
                {
                    "id": pid,
                    "nickname": stats["nickname"],
                    "score": stats["score"],
                    "first_hits": stats["first_hits"],
                    "total_whacks": stats["total_whacks"],
                }
                for pid, stats in players_sorted
            ],
            "winner": None,
            "game_over": not self.round_active,
        }

    # -------- actions --------

    async def handle_player_action(self, player_id: str, action: str, data: dict) -> dict:
        if action == "whack":
            return await self._handle_whack(player_id, data.get("hole_index"))
        elif action == "leave":
            self.players[player_id]["active"] = False
            self.set_dirty()
            await self.broadcast("admin-state", await self.get_admin_state())
            return {"status": "left"}
        elif action == "resume":
            self.players[player_id]["active"] = True
            self.set_dirty()
            await self.broadcast("admin-state", await self.get_admin_state())
            return {"status": "resumed"}
        return {"error": "Unknown action"}

    async def _handle_whack(self, player_id: str, hole_index: Optional[int]) -> dict:
        if not self.round_active:
            return {"error": "Round not active."}
        if hole_index is None or not (0 <= hole_index < NUM_HOLES):
            return {"error": "Invalid hole index."}
        if self.active_mole_hole is None:
            return {"error": "No mole currently active."}
        if hole_index != self.active_mole_hole:
            return {"error": "No mole at that hole."}

        player = self.players.get(player_id)
        if not player:
            return {"error": "Player not found."}
        if not player.get("active"):
            return {"error": "Resume your session before playing."}

        stats = self.player_stats.setdefault(
            player_id,
            {"nickname": player["nickname"], "score": 0, "first_hits": 0, "total_whacks": 0},
        )
        stats["total_whacks"] += 1

        # First player to hit this mole gets 3 points, else 1 point
        is_first = self.active_mole_claimed_by is None
        if is_first:
            self.active_mole_claimed_by = player_id
            stats["score"] += 3
            stats["first_hits"] += 1
            points = 3
            bonus = True
        else:
            stats["score"] += 1
            points = 1
            bonus = False

        # Mole disappears immediately
        self.active_mole_hole = None
        self.active_mole_claimed_by = None

        self.set_dirty()
        await self.broadcast("whack-result", {
            "player_id": player_id,
            "nickname": player["nickname"],
            "hole": hole_index,
            "points": points,
            "bonus": bonus,
            "new_score": stats["score"],
        })
        await self.broadcast("admin-state", await self.get_admin_state())

        return {
            "ok": True,
            "points": points,
            "bonus": bonus,
            "score": stats["score"],
        }

    async def handle_admin_action(self, action: str, data: dict) -> dict:
        if action == "start_round":
            return await self.start()
        elif action == "stop_round":
            return await self.stop()
        elif action == "reset_scores":
            self.player_stats = {}
            for pid, p in self.players.items():
                self.player_stats[pid] = {
                    "nickname": p["nickname"],
                    "score": 0,
                    "first_hits": 0,
                    "total_whacks": 0,
                }
            self.set_dirty()
            await self.broadcast("admin-state", await self.get_admin_state())
            return {"saved": True}
        return {"error": "Unknown admin action"}
