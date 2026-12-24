"""Game engine registry — maps game type string to engine class."""
from typing import Dict, Type, Optional
from uuid import UUID
from app.games.base import BaseGame
from app.games.bingo import BingoGame
from app.games.whackamole import WhackAMoleGame
from app.games.tictactoe import TicTacToeTournament


REGISTRY: Dict[str, Type[BaseGame]] = {
    "bingo": BingoGame,
    "whackamole": WhackAMoleGame,
    "tictactoe": TicTacToeTournament,
}


def create_game(game_type: str, game_id: UUID, config: dict = None) -> Optional[BaseGame]:
    cls = REGISTRY.get(game_type)
    if not cls:
        return None
    return cls(game_id, config or {})
