"""In-memory manager of live game instances with database persistence."""
import random
import uuid
import json
import logging
from typing import Dict, Optional, Any
from uuid import UUID
from sqlalchemy import select
from sqlalchemy.ext.asyncio import AsyncSession

from app.games.base import BaseGame
from app.games.registry import create_game
from app.database import AsyncSessionLocal
from app.models import Game as GameModel
from app.logging_config import get_logger

logger = get_logger("manager")


class GameManager:
    def __init__(self):
        self._games: Dict[str, BaseGame] = {}
        self._games_by_pin: Dict[str, BaseGame] = {}

    def _generate_pin(self) -> str:
        """Generate a unique 3-digit game pin."""
        for _ in range(200):
            pin = f"{random.randint(0, 999):03d}"
            if pin not in self._games_by_pin:
                return pin
        raise ValueError("No available game pins")

    async def create(self, game_type: str, admin_pin_hash: str, config: dict = None, db: AsyncSession = None) -> BaseGame:
        game_id = uuid.uuid4()
        pin = self._generate_pin()
        config = config or {}
        config["admin_pin_hash"] = admin_pin_hash
        config["pin"] = pin

        game = create_game(game_type, game_id, config)
        if not game:
            raise ValueError(f"Unknown game type: {game_type}")

        # Persist to database (UUID id for DB, pin is in config)
        if db is None:
            async with AsyncSessionLocal() as session:
                await self._persist_game(session, game_id, game_type, admin_pin_hash, config)
                await session.commit()
        else:
            await self._persist_game(db, game_id, game_type, admin_pin_hash, config)

        self._games[str(game_id)] = game
        self._games_by_pin[pin] = game
        logger.info("Game created", extra={"game_id": str(game_id), "pin": pin, "type": game_type})
        return game

    def get_by_pin(self, pin: str) -> Optional[BaseGame]:
        """Look up a game by its 3-digit pin."""
        return self._games_by_pin.get(pin)

    def remove(self, game_id: UUID | str):
        game = self._games.pop(str(game_id), None)
        if game:
            pin = game.config.get("pin")
            if pin:
                self._games_by_pin.pop(pin, None)

    async def _persist_game(self, db: AsyncSession, game_id: UUID, game_type: str, admin_pin_hash: str, config: dict):
        db_game = GameModel(
            id=game_id,
            type=game_type,
            admin_pin_hash=admin_pin_hash,
            status="lobby",
        )
        db_game.set_config(config)
        db.add(db_game)

    def get(self, game_id: UUID | str) -> Optional[BaseGame]:
        return self._games.get(str(game_id))

    def list(self) -> Dict[str, BaseGame]:
        return self._games

    async def load_from_db(self, db: AsyncSession) -> None:
        """Load all existing games from database into memory on startup."""
        result = await db.execute(select(GameModel).where(GameModel.status == "active"))
        db_games = result.scalars().all()

        for db_game in db_games:
            config = db_game.get_config()
            game = create_game(db_game.type, db_game.id, config)
            if game:
                # Restore state from JSON
                state = db_game.get_state()
                game.players = state.get("players", {})
                game.confirmed_winners = state.get("confirmed_winners", 0)
                game.winner_limit = state.get("winner_limit", 5)
                game.rig_mode = state.get("rig_mode", "fair")
                game.rig_target_player_id = state.get("rig_target_player_id")
                game.algorithm = state.get("algorithm", "random")
                game.tv_font_size = state.get("tv_font_size", 256)
                game.rules_showing = state.get("rules_showing", False)
                game.winner_announcement = state.get("winner_announcement")
                game.player_cards = state.get("player_cards", {})

                # Restore player cards and marks from player_cards
                for player_id, player_data in game.player_cards.items():
                    if player_id in game.players:
                        game.players[player_id]["marks"] = list(player_data.get("marks", []))
                        # Only set card if the card exists and is valid
                        if "card" in player_data and player_data["card"]:
                            game.players[player_id]["card"] = list(player_data["card"])

                if hasattr(game, "remaining") and "remaining" in state:
                    game.remaining = state.get("remaining", [])
                    game.called = state.get("called", [])
                    game.current_label = state.get("current_label")
                    game.previous_label = state.get("previous_label")
                    game._started = bool(state.get("started", bool(game.remaining)))
                    game.claims = state.get("claims", [])
                    game.blocked_patterns = set(state.get("blocked_patterns", []))
                    game.winners = state.get("winners", [])
                    game.won_players = set(state.get("won_players", []))
                    game.won_non_full_house = set(state.get("won_non_full_house", []))
                    game.full_house_won = bool(state.get("full_house_won", False))

                if hasattr(game, "round_active"):
                    game.round_active = state.get("round_active", False)
                    game.player_stats = state.get("player_stats", {})
                    game.active_mole_hole = state.get("active_mole_hole")
                    game.round_started_at = state.get("round_started_at")
                    game.round_ends_at = state.get("round_ends_at")

                if hasattr(game, "tournament_finished"):
                    game.tournament_finished = state.get("tournament_finished", False)
                    game.champion_id = state.get("champion_id")
                    game.current_round = state.get("current_round", 1)
                    game.bracket = state.get("bracket", [])
                    game.player_order = state.get("player_order", [])
                    # Matches will need to be restored separately

                self._games[str(db_game.id)] = game
                pin = config.get("pin")
                if pin:
                    self._games_by_pin[pin] = game
                logger.info("Game restored from DB", extra={"game_id": str(db_game.id), "type": db_game.type, "pin": pin})

    async def save_game_state(self, game: BaseGame, db: AsyncSession) -> None:
        """Persist a game's current state to the database."""
        if not game.is_dirty():
            return

        result = await db.execute(select(GameModel).where(GameModel.id == game.game_id))
        db_game = result.scalar_one_or_none()
        if not db_game:
            return

        state = {}
        # Common fields
        state["players"] = game.players
        state["confirmed_winners"] = getattr(game, "confirmed_winners", 0)
        state["winner_limit"] = getattr(game, "winner_limit", 5)
        state["rig_mode"] = getattr(game, "rig_mode", "fair")
        state["rig_target_player_id"] = getattr(game, "rig_target_player_id", None)
        state["algorithm"] = getattr(game, "algorithm", "random")
        state["tv_font_size"] = getattr(game, "tv_font_size", 256)
        state["rules_showing"] = getattr(game, "rules_showing", False)
        state["winner_announcement"] = getattr(game, "winner_announcement", None)

        # Bingo-specific
        if hasattr(game, "remaining"):
            state["remaining"] = game.remaining
            state["called"] = game.called
            state["current_label"] = game.current_label
            state["previous_label"] = game.previous_label
            state["claims"] = game.claims
            state["started"] = getattr(game, "_started", False)
            state["blocked_patterns"] = sorted(getattr(game, "blocked_patterns", []))
            state["winners"] = getattr(game, "winners", [])
            state["won_players"] = sorted(getattr(game, "won_players", []))
            state["won_non_full_house"] = sorted(getattr(game, "won_non_full_house", []))
            state["full_house_won"] = bool(getattr(game, "full_house_won", False))

        # Whack-a-mole-specific
        if hasattr(game, "round_active"):
            state["round_active"] = game.round_active
            state["player_stats"] = game.player_stats
            state["active_mole_hole"] = game.active_mole_hole
            if game.round_started_at:
                state["round_started_at"] = game.round_started_at.isoformat() if hasattr(game.round_started_at, "isoformat") else str(game.round_started_at)
            if game.round_ends_at:
                state["round_ends_at"] = game.round_ends_at.isoformat() if hasattr(game.round_ends_at, "isoformat") else str(game.round_ends_at)

        # Tic-tac-toe-specific
        if hasattr(game, "tournament_finished"):
            state["tournament_finished"] = game.tournament_finished
            state["champion_id"] = game.champion_id
            state["current_round"] = game.current_round
            state["bracket"] = game.bracket
            state["player_order"] = game.player_order

        db_game.set_state(state)
        db_game.tv_font_size = getattr(game, "tv_font_size", 256)
        db_game.winner_count = getattr(game, "confirmed_winners", 0)

        if getattr(game, "finished_at", None):
            db_game.finished_at = game.finished_at
            db_game.status = "finished"
        elif getattr(game, "_started", False) or getattr(game, "round_active", False) or getattr(game, "tournament_finished", False):
            db_game.status = "active"

        await db.commit()
        game.mark_clean()
        logger.debug("Game state persisted", extra={"game_id": str(game.game_id)})


manager = GameManager()
