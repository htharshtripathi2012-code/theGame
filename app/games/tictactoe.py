"""Tic-Tac-Toe March Madness tournament engine — production grade.
- Flexible single-elimination bracket based on player count (byes for odd numbers).
- Matches are first to 3 games (best-of-5).
- Rounds auto-advance — admin does nothing.
- Rogue player: no move within 60 seconds → auto-forfeit.
- TV shows full bracket.
"""
import asyncio
import math
import random
import uuid
from typing import Dict, Any, Optional, List
from datetime import datetime, timezone, timedelta
from uuid import UUID
from app.games.base import BaseGame
from app.events import manager
from app.logging_config import get_logger

logger = get_logger("games.tictactoe")

WINS_NEEDED = 3  # first to 3 wins per match
MOVE_TIMEOUT_SECONDS = 60  # rogue player timeout
ROGUE_CHECK_INTERVAL = 5  # seconds between rogue checks


def empty_board() -> List[List[Optional[str]]]:
    return [[None for _ in range(3)] for _ in range(3)]


def check_winner(board: List[List[Optional[str]]]) -> Optional[str]:
    """Return 'X', 'O', 'DRAW', or None."""
    lines: List[List[Optional[str]]] = []
    for r in range(3):
        lines.append([board[r][c] for c in range(3)])
    for c in range(3):
        lines.append([board[r][c] for r in range(3)])
    lines.append([board[i][i] for i in range(3)])
    lines.append([board[i][2 - i] for i in range(3)])

    for line in lines:
        if line[0] is not None and all(cell == line[0] for cell in line):
            return line[0]

    if all(cell is not None for row in board for cell in row):
        return "DRAW"
    return None


class TicTacToeMatch:
    """A single best-of-3 match between two players."""

    def __init__(
        self,
        match_id: str,
        player1_id: str,
        player2_id: str,
        round_number: int,
        match_number: int,
        wins_needed: int = WINS_NEEDED,
    ):
        self.match_id = match_id
        self.player1_id = player1_id
        self.player2_id = player2_id
        self.round_number = round_number
        self.match_number = match_number
        self.wins_needed = wins_needed
        self.p1_wins = 0
        self.p2_wins = 0
        self.current_board = empty_board()
        self.current_turn: str = player1_id
        self.current_piece: str = "X"
        self.status: str = "pending"
        self.winner_id: Optional[str] = None
        self.game_history: List[dict] = []
        self.move_deadline: Optional[datetime] = None
        self.rogue_forfeit_id: Optional[str] = None
        self.created_at = datetime.now(timezone.utc)
        self.finished_at: Optional[datetime] = None
        self._rogue_task: Optional[asyncio.Task] = None

    def start(self):
        self.status = "active"
        self.current_turn = self.player1_id
        self.current_piece = "X"
        self.current_board = empty_board()
        self.move_deadline = datetime.now(timezone.utc) + timedelta(seconds=MOVE_TIMEOUT_SECONDS)

    def schedule_rogue_check(self, tournament: "TicTacToeTournament"):
        """Start the rogue-player watchdog for this match."""

        async def check():
            try:
                while self.status == "active":
                    await asyncio.sleep(ROGUE_CHECK_INTERVAL)
                    if (
                        self.move_deadline
                        and datetime.now(timezone.utc) > self.move_deadline
                        and self.status == "active"
                    ):
                        rogue = self.current_turn
                        self.rogue_forfeit(rogue, tournament)
                        return
            except asyncio.CancelledError:
                pass

        self._rogue_task = asyncio.create_task(check())

    def cancel_rogue_check(self):
        if self._rogue_task:
            self._rogue_task.cancel()
            self._rogue_task = None

    def make_move(self, player_id: str, position: int) -> dict:
        if self.status == "finished":
            return {"error": "Match already finished."}
        if player_id != self.current_turn:
            return {"error": "Not your turn."}

        row, col = divmod(position, 3)
        if not (0 <= row < 3 and 0 <= col < 3):
            return {"error": "Invalid position."}
        if self.current_board[row][col] is not None:
            return {"error": "Cell already occupied."}

        self.current_board[row][col] = self.current_piece
        winner = check_winner(self.current_board)

        game_result = None
        if winner:
            game_result = {"winner": winner, "board": [row[:] for row in self.current_board]}
            self.game_history.append(game_result)

            if winner == "X":
                self.p1_wins += 1
            elif winner == "O":
                self.p2_wins += 1

            if self.p1_wins >= self.wins_needed:
                self.winner_id = self.player1_id
                self.status = "finished"
                self.finished_at = datetime.now(timezone.utc)
                self.cancel_rogue_check()
            elif self.p2_wins >= self.wins_needed:
                self.winner_id = self.player2_id
                self.status = "finished"
                self.finished_at = datetime.now(timezone.utc)
                self.cancel_rogue_check()
            else:
                # Next game in match; alternate starter
                self.current_board = empty_board()
                self.current_turn = self.player2_id if self.current_turn == self.player1_id else self.player1_id
                self.current_piece = "X" if self.current_turn == self.player1_id else "O"
                self.move_deadline = datetime.now(timezone.utc) + timedelta(seconds=MOVE_TIMEOUT_SECONDS)
        else:
            self.current_turn = self.player2_id if self.current_turn == self.player1_id else self.player1_id
            self.current_piece = "O" if self.current_piece == "X" else "X"
            self.move_deadline = datetime.now(timezone.utc) + timedelta(seconds=MOVE_TIMEOUT_SECONDS)

        return {"ok": True, "winner": winner, "game_result": game_result, "match_finished": self.status == "finished"}

    def rogue_forfeit(self, player_id: str, tournament: "TicTacToeTournament"):
        """Mark a player as rogue (forfeit). Opponent advances."""
        self.rogue_forfeit_id = player_id
        self.winner_id = self.player2_id if player_id == self.player1_id else self.player1_id
        self.status = "finished"
        self.finished_at = datetime.now(timezone.utc)
        self.cancel_rogue_check()
        tournament._mark_match_finished(self)
        logger.warning(
            "Rogue player forfeit",
            extra={"match_id": self.match_id, "rogue": player_id, "winner": self.winner_id},
        )
        # Trigger round completion check
        asyncio.create_task(tournament._check_round_complete(self.round_number))

    def to_dict(self, include_private: bool = False) -> dict:
        return {
            "match_id": self.match_id,
            "round": self.round_number,
            "match": self.match_number,
            "player1_id": self.player1_id,
            "player2_id": self.player2_id,
            "p1_wins": self.p1_wins,
            "p2_wins": self.p2_wins,
            "status": self.status,
            "winner_id": self.winner_id,
            "current_board": self.current_board if include_private else None,
            "current_turn": self.current_turn if include_private else None,
            "game_history": self.game_history,
            "rogue_forfeit": self.rogue_forfeit_id,
        }


class TicTacToeTournament(BaseGame):
    def __init__(self, game_id: UUID, config: dict = None):
        super().__init__(game_id, config)
        self.wins_needed: int = int(config.get("wins_needed", WINS_NEEDED)) if config else WINS_NEEDED
        self.tv_font_size: int = int(config.get("tv_font_size", 256)) if config else 256
        self.player_order: List[str] = []
        self.matches: Dict[str, TicTacToeMatch] = {}
        self.current_round: int = 1
        self.bracket: List[List[dict]] = []
        self.champion_id: Optional[str] = None
        self.tournament_finished: bool = False
        self._advance_task: Optional[asyncio.Task] = None
        self._advancing_round: bool = False

    # -------- lifecycle --------

    async def start(self) -> dict:
        if self.tournament_finished:
            return await self.get_admin_state()

        player_ids = list(self.players.keys())
        if len(player_ids) < 2:
            return {"error": "Need at least 2 players to start a tournament."}

        random.shuffle(player_ids)
        self.player_order = player_ids
        self._build_bracket()
        self.current_round = 1
        self.tournament_finished = False
        self.champion_id = None

        self._start_round(1)
        self._advance_task = asyncio.create_task(self._auto_advance_loop())

        self.set_dirty()
        await self.broadcast("state", await self.get_public_state())
        await self.broadcast("admin-state", await self.get_admin_state())
        logger.info("Tic-tac-toe tournament started", extra={"game_id": str(self.game_id), "players": len(player_ids)})
        return await self.get_admin_state()

    async def stop(self) -> dict:
        self.tournament_finished = True
        # Cancel all rogue checks
        for m in self.matches.values():
            m.cancel_rogue_check()
        if self._advance_task:
            self._advance_task.cancel()
            self._advance_task = None
        self.set_dirty()
        await self.broadcast("state", await self.get_public_state())
        await self.broadcast("admin-state", await self.get_admin_state())
        logger.info("Tic-tac-toe tournament stopped", extra={"game_id": str(self.game_id)})
        return await self.get_admin_state()

    def _build_bracket(self):
        """Build single-elimination bracket with byes for non-power-of-2."""
        n = len(self.player_order)
        target = 1
        while target < n:
            target *= 2

        byes = target - n
        active_players = self.player_order[: n - byes] if byes > 0 else self.player_order[:]
        bye_players = self.player_order[n - byes:] if byes > 0 else []

        round1_matches = []
        for i in range(0, len(active_players), 2):
            p1 = active_players[i]
            p2 = active_players[i + 1] if i + 1 < len(active_players) else None
            if p2 is None:
                bye_players.append(p1)
            else:
                round1_matches.append((p1, p2))

        self.bracket = []
        round_entries = []
        match_num = 1
        for p1, p2 in round1_matches:
            match_id = str(uuid.uuid4())
            match = TicTacToeMatch(match_id, p1, p2, round_number=1, match_number=match_num, wins_needed=self.wins_needed)
            self.matches[match_id] = match
            round_entries.append({
                "match_id": match_id,
                "player1_id": p1,
                "player2_id": p2,
                "status": "pending",
            })
            match_num += 1

        for pid in bye_players:
            round_entries.append({
                "match_id": None,
                "player1_id": pid,
                "player2_id": None,
                "status": "bye",
                "note": "Bye - advances automatically",
            })

        self.bracket.append(round_entries)

        rounds_needed = int(math.log2(target))
        for r in range(2, rounds_needed + 1):
            self.bracket.append([])

    def _start_round(self, round_number: int):
        if round_number > len(self.bracket):
            return
        for entry in self.bracket[round_number - 1]:
            if entry["status"] == "pending":
                match = self.matches[entry["match_id"]]
                match.start()
                match.schedule_rogue_check(self)

    def _mark_match_finished(self, match: "TicTacToeMatch"):
        if 1 <= match.round_number <= len(self.bracket):
            for entry in self.bracket[match.round_number - 1]:
                if entry.get("match_id") == match.match_id:
                    entry["status"] = "finished"
                    entry["winner_id"] = match.winner_id

    async def _auto_advance_loop(self):
        try:
            while not self.tournament_finished:
                await asyncio.sleep(3)
                round_entries = self.bracket[self.current_round - 1]
                all_done = all(
                    e["status"] in ("finished", "bye") for e in round_entries
                )
                if all_done:
                    await self._advance_round()
        except asyncio.CancelledError:
            pass

    async def _check_round_complete(self, round_number: int):
        if round_number != self.current_round:
            return
        round_entries = self.bracket[round_number - 1]
        all_done = all(
            e["status"] in ("finished", "bye") for e in round_entries
        )
        if all_done:
            await self._advance_round()

    async def _advance_round(self):
        if self.tournament_finished or self._advancing_round:
            return
        self._advancing_round = True
        try:
            await self._do_advance_round()
        finally:
            self._advancing_round = False

    async def _do_advance_round(self):
        winners: List[str] = []
        for entry in self.bracket[self.current_round - 1]:
            if entry["status"] == "bye":
                winners.append(entry["player1_id"])
            elif entry["status"] == "finished":
                match = self.matches.get(entry["match_id"])
                if match and match.winner_id:
                    winners.append(match.winner_id)

        if len(winners) == 1:
            self.champion_id = winners[0]
            self.tournament_finished = True
            if self._advance_task:
                self._advance_task.cancel()
                self._advance_task = None
            self.set_dirty()
            await self.broadcast("state", await self.get_public_state())
            await self.broadcast("admin-state", await self.get_admin_state())
            logger.info("Tournament complete", extra={"game_id": str(self.game_id), "champion": self.champion_id})
            return

        next_round = self.current_round + 1
        self.current_round = next_round

        while len(self.bracket) < next_round:
            self.bracket.append([])

        round_entries = []
        match_num = 1
        for i in range(0, len(winners), 2):
            p1 = winners[i]
            p2 = winners[i + 1] if i + 1 < len(winners) else None
            if p2 is None:
                round_entries.append({
                    "match_id": None,
                    "player1_id": p1,
                    "player2_id": None,
                    "status": "bye",
                    "note": "Bye - advances automatically",
                })
            else:
                match_id = str(uuid.uuid4())
                match = TicTacToeMatch(
                    match_id, p1, p2,
                    round_number=next_round,
                    match_number=match_num,
                    wins_needed=self.wins_needed,
                )
                self.matches[match_id] = match
                round_entries.append({
                    "match_id": match_id,
                    "player1_id": p1,
                    "player2_id": p2,
                    "status": "pending",
                })
                match_num += 1

        self.bracket[next_round - 1] = round_entries
        self._start_round(next_round)
        self.set_dirty()
        await self.broadcast("state", await self.get_public_state())
        await self.broadcast("admin-state", await self.get_admin_state())

    # -------- state --------

    async def get_public_state(self) -> dict:
        matches_detail = {
            mid: m.to_dict(include_private=True)
            for mid, m in self.matches.items()
        }
        return {
            "game_id": str(self.game_id),
            "type": "tictactoe",
            "current_round": self.current_round,
            "bracket": self.bracket,
            "matches": matches_detail,
            "champion_id": self.champion_id,
            "tournament_finished": self.tournament_finished,
            "players": [
                {"id": pid, "nickname": p["nickname"], "score": p.get("score", 0)}
                for pid, p in self.players.items()
            ],
            "wins_needed": self.wins_needed,
        }

    async def get_admin_state(self) -> dict:
        matches_detail = {}
        for mid, m in self.matches.items():
            matches_detail[mid] = m.to_dict(include_private=True)

        return {
            "game_id": str(self.game_id),
            "type": "tictactoe",
            "current_round": self.current_round,
            "bracket": self.bracket,
            "matches": matches_detail,
            "champion_id": self.champion_id,
            "tournament_finished": self.tournament_finished,
            "players": [
                {"id": pid, "nickname": p["nickname"], "score": p.get("score", 0), "active": p["active"]}
                for pid, p in self.players.items()
            ],
            "wins_needed": self.wins_needed,
        }

    # -------- actions --------

    async def handle_player_action(self, player_id: str, action: str, data: dict) -> dict:
        if action == "move":
            match_id = data.get("match_id")
            position = data.get("position")
            if match_id is None or position is None:
                return {"error": "match_id and position are required."}
            match = self.matches.get(str(match_id))
            if not match:
                return {"error": "Match not found."}
            result = match.make_move(player_id, position)
            if not result.get("error"):
                self.set_dirty()
                if result.get("match_finished"):
                    self._mark_match_finished(match)
                await self.broadcast("admin-state", await self.get_admin_state())
                await self.broadcast("state", await self.get_public_state())
                if result.get("match_finished"):
                    # Check if round is complete -> auto-advance
                    asyncio.create_task(self._check_round_complete(match.round_number))
            return result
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

    async def handle_admin_action(self, action: str, data: dict) -> dict:
        if action == "reset_tournament":
            for m in self.matches.values():
                m.cancel_rogue_check()
            self.player_order = []
            self.matches = {}
            self.current_round = 1
            self.bracket = []
            self.champion_id = None
            self.tournament_finished = False
            self.set_dirty()
            await self.broadcast("admin-state", await self.get_admin_state())
            return {"saved": True}
        return {"error": "Unknown admin action"}
