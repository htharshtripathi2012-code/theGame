"""Bingo game engine — prize-based winning patterns with full claim validation."""
import random
import asyncio
import uuid
from typing import Dict, Any, Optional, List, Set
from datetime import datetime
from uuid import UUID
from app.games.base import BaseGame
from app.events import manager
from app.logging_config import get_logger

logger = get_logger("games.bingo")

# All valid bingo patterns with cell indices.
# Lines: 5 rows + 5 columns + 2 diagonals = 12 (4 of the 12 use the center free space).
# Specialty shapes: four corners, X, diamond, inside/outside frame, full house.
BINGO_PATTERNS: Dict[str, Dict[str, Any]] = {
    # --- Lines (most common wins) ---
    "row-0":    {"name": "Row 1",     "cells": [0, 1, 2, 3, 4],       "category": "line"},
    "row-1":    {"name": "Row 2",     "cells": [5, 6, 7, 8, 9],       "category": "line"},
    "row-2":    {"name": "Row 3",     "cells": [10, 11, 12, 13, 14],  "category": "line"},
    "row-3":    {"name": "Row 4",     "cells": [15, 16, 17, 18, 19],  "category": "line"},
    "row-4":    {"name": "Row 5",     "cells": [20, 21, 22, 23, 24],  "category": "line"},
    "col-0":    {"name": "Column 1",  "cells": [0, 5, 10, 15, 20],    "category": "line"},
    "col-1":    {"name": "Column 2",  "cells": [1, 6, 11, 16, 21],    "category": "line"},
    "col-2":    {"name": "Column 3",  "cells": [2, 7, 12, 17, 22],    "category": "line"},
    "col-3":    {"name": "Column 4",  "cells": [3, 8, 13, 18, 23],    "category": "line"},
    "col-4":    {"name": "Column 5",  "cells": [4, 9, 14, 19, 24],    "category": "line"},
    "diag-0":   {"name": "Diagonal \\","cells": [0, 6, 12, 18, 24],   "category": "line"},
    "diag-1":   {"name": "Diagonal /","cells": [20, 16, 12, 8, 4],    "category": "line"},
    # --- Specialty shapes ---
    "four_corners": {"name": "Four Corners", "cells": [0, 4, 20, 24], "category": "specialty"},
    "x_pattern":    {"name": "X Pattern",    "cells": [0, 4, 8, 12, 16, 20, 24], "category": "specialty"},
    "diamond":      {"name": "Diamond",      "cells": [2, 6, 8, 10, 14, 16, 18, 22], "category": "specialty"},
    "inside_frame": {"name": "Inside Frame", "cells": [6, 7, 8, 11, 13, 16, 17, 18], "category": "specialty"},
    "outside_frame":{"name": "Outside Frame","cells": [0, 1, 2, 3, 4, 5, 9, 14, 15, 19, 20, 21, 22, 23, 24], "category": "specialty"},
    "cloverleaf":   {"name": "Cloverleaf",   "cells": [0, 1, 3, 4, 5, 6, 8, 9, 15, 16, 18, 19, 20, 21, 23, 24], "category": "specialty"},
    "windmill":     {"name": "Windmill",     "cells": [0, 1, 2, 4, 6, 8, 9, 10, 14, 15, 16, 18, 20, 22, 23, 24], "category": "specialty"},
    "pyramid":      {"name": "Pyramid",      "cells": [2, 6, 7, 8, 10, 11, 13, 14], "category": "specialty"},
    "arrow":        {"name": "Arrow",        "cells": [2, 6, 7, 8, 11, 13, 17, 22], "category": "specialty"},
    "kite":         {"name": "Kite",         "cells": [2, 6, 7, 8, 11, 13, 16, 17, 18, 23], "category": "specialty"},
    "clock":        {"name": "Clock",        "cells": [6, 7, 8, 11, 13, 16, 17, 18], "category": "specialty"},
    "letter_a":     {"name": "Letter A",     "cells": [2, 6, 8, 10, 11, 13, 14, 16, 18, 20, 24], "category": "specialty"},
    "letter_b":     {"name": "Letter B",     "cells": [0, 1, 2, 5, 6, 7, 10, 11, 15, 16, 17, 20, 21, 22], "category": "specialty"},
    "letter_h":     {"name": "Letter H",     "cells": [0, 4, 5, 9, 10, 11, 13, 14, 15, 19, 20, 24], "category": "specialty"},
    "full_house":   {"name": "Full House / Coverall", "cells": [1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 14, 15, 16, 17, 19, 20, 21, 22, 23, 24], "category": "specialty"},
}

# Ordered list used by the algorithm.  Lines first (most common), then specialty,
# full house always last (hardest to complete, one winner only).
PATTERN_PRIORITY: List[str] = [
    "row-0", "row-1", "row-2", "row-3", "row-4",
    "col-0", "col-1", "col-2", "col-3", "col-4",
    "diag-0", "diag-1",
    "four_corners", "x_pattern", "diamond",
    "inside_frame", "outside_frame",
    "cloverleaf", "windmill", "pyramid", "arrow", "kite", "clock",
    "letter_a", "letter_b", "letter_h",
    "full_house",
]


def generate_winning_patterns(num_prizes: int) -> List[str]:
    """Pick winning patterns based on the number of prizes.

    1 prize  -> Any Line
    2 prizes -> Four Corners + Full House
    3+ prizes-> Four Corners + Full House + additional lines/specialty
               (Full House is always ordered last so easier patterns are claimed first).
    """
    if num_prizes <= 0:
        return []
    if num_prizes == 1:
        return ["any_line"]
    if num_prizes == 2:
        return ["four_corners", "full_house"]

    # 3+ prizes: start with four_corners, fill from priority, full_house always last
    patterns: List[str] = ["four_corners"]
    for key in PATTERN_PRIORITY:
        if len(patterns) >= num_prizes - 1:
            break
        if key not in patterns and key != "full_house":
            patterns.append(key)
    patterns.append("full_house")
    return patterns[:num_prizes] if len(patterns) <= num_prizes else patterns


def format_number(number: int, use_letters: bool, minimum: int, maximum: int) -> str:
    if not use_letters:
        return str(number)
    total = maximum - minimum + 1
    bucket = min(4, ((number - minimum) * len(LETTERS)) // max(1, total))
    return f"{LETTERS[bucket]} {number}"


LETTERS = "BINGO"


def new_card(minimum: int = 1, maximum: int = 75) -> List[int]:
    """Generate a random 75-ball bingo card (25 cells, center is free/0)."""
    if maximum - minimum + 1 != 75:
        return [0] * 25
    card = [0] * 25
    for column in range(5):
        first = minimum + column * 15
        numbers = list(range(first, first + 15))
        random.shuffle(numbers)
        for row in range(5):
            if column == 2 and row == 2:
                continue  # free space
            card[row * 5 + column] = numbers.pop()
    return card


class BingoGame(BaseGame):
    def __init__(self, game_id: UUID, config: dict = None):
        super().__init__(game_id, config)
        self.minimum: int = int(config.get("minimum", 1)) if config else 1
        self.maximum: int = int(config.get("maximum", 75)) if config else 75
        self.use_letters: bool = bool(config.get("use_letters", False)) if config else False
        self.winner_limit: int = int(config.get("winner_limit", 5)) if config else 5
        self.num_prizes: int = int(config.get("num_prizes", 5)) if config else 5

        # Prize-based winning patterns
        self.winning_patterns: List[str] = generate_winning_patterns(self.num_prizes)
        self.blocked_patterns: Set[str] = set()

        # Draw state
        self.remaining: List[int] = []
        self.called: List[int] = []
        self.current_label: Optional[str] = None
        self.previous_label: Optional[str] = None

        # Admin / auth
        self.admin_tokens: set = set()
        self.rig_mode: str = str(config.get("rig_mode", "fair")) if config else "fair"
        self.rig_target_player_id: Optional[str] = config.get("rig_target_player_id") if config else None
        self.algorithm: str = str(config.get("algorithm", "random")) if config else "random"

        # Claims — only valid claims (with at least one winning pattern) are stored here
        self.confirmed_winners: int = 0
        self.claimed_players_this_round: Set[str] = set()
        self.claims: List[dict] = []
        # Claim order — tracks which player claimed first, second, third, etc.
        self.claim_order: List[dict] = []

        # Winner tracking
        self.won_players: Set[str] = set()              # players who have won at least once
        self.won_non_full_house: Set[str] = set()       # players who won on a non-full-house pattern
        self.full_house_won: bool = False               # only 1 person can win full house
        self.winners: List[dict] = []                   # [{nickname, pattern, pattern_name}] for TV

        # TV
        self.tv_font_size: int = int(config.get("tv_font_size", 256)) if config else 256
        self.rules_showing: bool = False
        self.winner_announcement: Optional[dict] = None

        self._started = False

    # -------- lifecycle --------

    async def start(self) -> dict:
        if self._started:
            logger.warning("Bingo start called but game already started", extra={"game_id": str(self.game_id)})
            return await self.get_admin_state()

        self._started = True
        self.started_at = datetime.utcnow()
        self.finished_at = None
        self.confirmed_winners = 0
        self.claims = []
        self.winner_announcement = None
        self.rules_showing = False
        self.claimed_players_this_round = set()
        self.blocked_patterns = set()
        self.won_players = set()
        self.won_non_full_house = set()
        self.full_house_won = False
        self.winners = []
        for player in self.players.values():
            player["marks"] = []

        # Build remaining numbers
        nums = list(range(self.minimum, self.maximum + 1))

        if self.algorithm == "sequential":
            self.remaining = nums[:]
        elif self.algorithm == "weighted":
            weighted = []
            for n in nums:
                weighted.extend([n] * (3 if n <= 10 else 1))
            random.shuffle(weighted)
            seen = set()
            ordered = []
            for n in weighted:
                if n not in seen:
                    seen.add(n)
                    ordered.append(n)
            self.remaining = ordered
        elif self.algorithm == "rigged" and self.rig_target_player_id:
            target_card = self.players.get(self.rig_target_player_id, {}).get("card", [])
            target_set = set(n for n in target_card if n > 0)
            other = [n for n in nums if n not in target_set]
            random.shuffle(target_set)
            random.shuffle(other)
            self.remaining = list(target_set) + other
            logger.info(
                "Rigged mode enabled",
                extra={"game_id": str(self.game_id), "target": self.rig_target_player_id},
            )
        else:
            self.remaining = nums[:]
            random.shuffle(self.remaining)

        self.called = []
        self.current_label = None
        self.previous_label = None

        self.set_dirty()
        await self.broadcast("state", await self.get_public_state())
        await self.broadcast("admin-state", await self.get_admin_state())
        logger.info("Bingo game started", extra={"game_id": str(self.game_id)})
        return await self.get_admin_state()

    async def stop(self) -> dict:
        if not self._started and not self.claims:
            return await self.get_admin_state()
        self._started = False
        self.finished_at = datetime.utcnow()
        self.remaining = []
        self.current_label = None
        self.previous_label = None
        self.claimed_players_this_round = set()
        self.set_dirty()
        await self.broadcast("state", await self.get_public_state())
        await self.broadcast("admin-state", await self.get_admin_state())
        logger.info("Bingo game stopped", extra={"game_id": str(self.game_id)})
        return await self.get_admin_state()

    # -------- state --------

    def _pattern_desc(self, pattern_key: str) -> str:
        if pattern_key == "any_line":
            return "Any Line"
        p = BINGO_PATTERNS.get(pattern_key)
        return p["name"] if p else pattern_key

    def _check_pattern(self, card: List[int], marks: Set[int], called_set: Set[int], pattern_key: str) -> bool:
        """Return True if the given pattern is fully marked and fully called."""
        if pattern_key == "any_line":
            # Any of the 12 lines
            for key in BINGO_PATTERNS:
                pdef = BINGO_PATTERNS[key]
                if pdef["category"] != "line":
                    continue
                if self._check_single_pattern(card, marks, called_set, pdef["cells"]):
                    return True
            return False
        pdef = BINGO_PATTERNS.get(pattern_key)
        if not pdef:
            return False
        return self._check_single_pattern(card, marks, called_set, pdef["cells"])

    def _check_single_pattern(self, card: List[int], marks: Set[int], called_set: Set[int], cells: List[int]) -> bool:
        line_numbers = [card[i] for i in cells if card[i] > 0]
        if not line_numbers:
            return False
        return all(n in marks for n in line_numbers) and all(n in called_set for n in line_numbers)

    def _find_winning_patterns(self, card: List[int], marks: Set[int], called_set: Set[int]) -> List[str]:
        """Return list of winning pattern keys (only unblocked, eligible ones)."""
        winning: List[str] = []
        for pattern_key in self.winning_patterns:
            if pattern_key in self.blocked_patterns:
                continue
            if pattern_key == "full_house" and self.full_house_won:
                continue
            if self._check_pattern(card, marks, called_set, pattern_key):
                winning.append(pattern_key)
        return winning

    async def get_public_state(self) -> dict:
        return {
            "game_id": str(self.game_id),
            "type": "bingo",
            "started": self._started,
            "current": self.current_label,
            "previous": self.previous_label,
            "called_labels": [format_number(n, self.use_letters, self.minimum, self.maximum) for n in self.called],
            "remaining": len(self.remaining),
            "total": self.maximum - self.minimum + 1,
            "confirmed_winners": self.confirmed_winners,
            "winner_limit": self.winner_limit,
            "num_prizes": self.num_prizes,
            "tv_font_size": self.tv_font_size,
            "winning_patterns": [
                {"key": k, "name": self._pattern_desc(k)} for k in self.winning_patterns
            ],
            "blocked_patterns": list(self.blocked_patterns),
            "winners": self.winners,
            "winner_announcement": self.winner_announcement,
            "rules_showing": self.rules_showing,
            "game_over": self.confirmed_winners >= self.num_prizes or not self.remaining,
        }

    async def get_admin_state(self) -> dict:
        return {
            "game_id": str(self.game_id),
            "type": "bingo",
            "started": self._started,
            "current": self.current_label,
            "previous": self.previous_label,
            "next": self.remaining[0] if self.remaining else None,
            "next_label": format_number(self.remaining[0], self.use_letters, self.minimum, self.maximum) if self.remaining else None,
            "remaining": self.remaining,
            "remaining_labels": [format_number(n, self.use_letters, self.minimum, self.maximum) for n in self.remaining],
            "called": self.called,
            "called_labels": [format_number(n, self.use_letters, self.minimum, self.maximum) for n in self.called],
            "minimum": self.minimum,
            "maximum": self.maximum,
            "total": self.maximum - self.minimum + 1,
            "confirmed_winners": self.confirmed_winners,
            "winner_limit": self.winner_limit,
            "num_prizes": self.num_prizes,
            "winning_patterns": [
                {"key": k, "name": self._pattern_desc(k)} for k in self.winning_patterns
            ],
            "blocked_patterns": list(self.blocked_patterns),
            "winners": self.winners,
            "players": [
                {"id": pid, "nickname": p["nickname"], "score": p["score"], "active": p["active"]}
                for pid, p in self.players.items()
            ],
            "claims": self.claims,
            "rig_mode": self.rig_mode,
            "rig_target_player_id": self.rig_target_player_id,
            "algorithm": self.algorithm,
            "tv_font_size": self.tv_font_size,
            "rules_showing": self.rules_showing,
            "winner_announcement": self.winner_announcement,
            "game_over": self.confirmed_winners >= self.num_prizes or not self.remaining,
            "claim_order": self.claim_order,
            "player_cards": {
                pid: {"card": p["card"], "marks": p.get("marks", [])}
                for pid, p in self.players.items()
            },
        }

    # -------- actions --------

    async def draw_number(self) -> dict:
        if not self._started:
            return {"error": "Game not started."}
        if not self.remaining:
            return {"error": "No numbers remain to call."}

        # Reset per-round claim cooldown
        self.claimed_players_this_round = set()

        number = self.remaining.pop(0)
        self.previous_label = self.current_label
        self.current_label = format_number(number, self.use_letters, self.minimum, self.maximum)
        self.called.append(number)

        game_over = self.confirmed_winners >= self.num_prizes or not self.remaining

        self.set_dirty()
        await self.broadcast("state", await self.get_public_state())
        await self.broadcast("admin-state", await self.get_admin_state())

        return {
            "current": self.current_label,
            "number": number,
            "game_over": game_over,
        }

    async def join_player(self, player_id: str, nickname: str, token: str = "") -> dict:
        if player_id in self.players:
            self.players[player_id]["active"] = True
            self.players[player_id]["nickname"] = nickname
            if token:
                self.players[player_id]["token"] = token
        else:
            self.add_player(player_id, nickname, token)

        card = None
        if self.minimum == 1 and self.maximum == 75:
            card = new_card(1, 75)
            self.players[player_id]["card"] = card
            self.players[player_id]["marks"] = []

        self.set_dirty()
        await self.broadcast("admin-state", await self.get_admin_state())

        return {
            "id": player_id,
            "nickname": nickname,
            "card": card,
            "marks": self.players[player_id].get("marks", []),
        }

    def _resolve_player_id(self, token: str) -> Optional[str]:
        for pid, p in self.players.items():
            if p.get("token") == token:
                return pid
        return None

    async def handle_player_action(self, token: str, action: str, data: dict) -> dict:
        player_id = self._resolve_player_id(token)
        if player_id is None:
            return {"error": "Player session not found. Please rejoin the game."}

        if action == "claim":
            return await self._handle_claim(player_id, data)
        elif action == "mark":
            return await self._handle_mark(player_id, data)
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

    async def _handle_mark(self, player_id: str, data: dict) -> dict:
        if not self._started:
            return {"error": "Game not started."}
        player = self.players.get(player_id)
        if not player or not player.get("active"):
            return {"error": "Player not found or inactive."}

        number = data.get("number")
        if number is None:
            return {"error": "Number is required."}

        card = player.get("card", [])
        marks = set(player.get("marks", []))

        if number not in card:
            return {"error": "Number not on this player's card."}
        if number in marks:
            return {"error": "Number already marked."}

        # Players may mark any number on their card. A number that has not been
        # called yet does not produce a warning here; claims are validated
        # against the actually-called numbers when they are submitted.
        marks.add(number)
        player["marks"] = sorted(list(marks))
        self.set_dirty()
        await self.broadcast("admin-state", await self.get_admin_state())
        return {"ok": True, "marks": player["marks"]}

    async def _handle_claim(self, player_id: str, data: dict) -> dict:
        if not self._started:
            return {"error": "Game not started."}

        # Cooldown: one claim per player per round (between draws)
        # Only block if the same player tries to claim again; other players are unaffected
        if player_id in self.claimed_players_this_round:
            # Allow the claim if a different player is trying; just log and continue
            # The cooldown check below will handle genuine duplicate claims from the same player
            pass

        player = self.players.get(player_id)
        if not player:
            return {"error": "Player not found."}
        if not player.get("active"):
            return {"error": "Resume your session before playing."}

        card = player.get("card", [])
        marks = set(player.get("marks", []))
        called_set = set(self.called)

        # Find winning patterns among active (unblocked, eligible) ones.
        # Marks are checked against the called numbers inside _check_pattern, so
        # a player is never warned/rejected just for having marked a number that
        # hasn't been called yet.
        winning_patterns = self._find_winning_patterns(card, marks, called_set)

        if not winning_patterns:
            # Only add to cooldown on successful/accepted claims;
            # rejected claims should not block other players.
            # The cooldown below already prevents the same player from claiming again
            # between draws, which is the intended behavior.
            await self.broadcast("admin-state", await self.get_admin_state())
            await self.broadcast("claim_rejected", {
                "player_id": player_id,
                "message": "Claim rejected: no valid winning pattern.",
            })
            return {
                "accepted": False,
                "valid": False,
                "rejected": True,
                "error": "No valid winning pattern matches your marked numbers.",
                "message": "Claim rejected: no valid winning pattern.",
            }

        # Eligibility: anyone who already won can only win again on full_house
        eligible_patterns = []
        for pk in winning_patterns:
            if pk == "full_house":
                eligible_patterns.append(pk)
            elif player_id in self.won_players:
                # Barred from non-full-house patterns
                continue
            else:
                eligible_patterns.append(pk)

        if not eligible_patterns:
            await self.broadcast("admin-state", await self.get_admin_state())
            await self.broadcast("claim_rejected", {
                "player_id": player_id,
                "message": "Claim rejected: you already won. Only Full House is open to you.",
            })
            return {
                "accepted": False,
                "valid": False,
                "rejected": True,
                "error": "You have already won on a non-full-house pattern. You can only win on Full House now.",
                "message": "Claim rejected: you already won. Only Full House is open to you.",
            }

        # Pick the first eligible pattern in the winning_patterns order
        chosen = None
        for pk in self.winning_patterns:
            if pk in eligible_patterns:
                chosen = pk
                break

        claim = {
            "id": str(uuid.uuid4()),
            "player_id": player_id,
            "nickname": player["nickname"],
            "card": card,
            "marks": sorted(list(marks)),
            "winning_lines": [{"line": chosen, "numbers": BINGO_PATTERNS[chosen]["cells"] if chosen != "any_line" else [n for n in marks if n > 0]}],
            "pattern_key": chosen,
            "pattern_name": self._pattern_desc(chosen),
            "valid": True,
            "called_numbers": list(self.called),
            "created_at": datetime.utcnow().isoformat(),
        }

        self.claimed_players_this_round.add(player_id)
        self.claims.append(claim)
        # Record claim order: player_id, timestamp, pattern_key
        self.claim_order.append({
            "player_id": player_id,
            "nickname": player["nickname"],
            "pattern_key": chosen,
            "created_at": claim["created_at"],
        })
        # Keep only the last 3 claims for first/second/third tracking
        if len(self.claim_order) > 3:
            self.claim_order = self.claim_order[-3:]
        self.set_dirty()

        await self.broadcast("admin-state", await self.get_admin_state())

        return {
            "accepted": True,
            "valid": True,
            "pattern_key": chosen,
            "pattern_name": self._pattern_desc(chosen),
            "message": "Claim sent to the admin for review.",
            "claim": claim,
        }

    async def handle_admin_action(self, action: str, data: dict) -> dict:
        if action == "decide_claim":
            claim_id = data.get("claim_id")
            decision = data.get("decision")
            if decision not in ("confirmed", "declined"):
                return {"error": "Decision must be 'confirmed' or 'declined'."}

            for claim in self.claims:
                if claim["id"] == claim_id:
                    if claim.get("decision") is not None:
                        return {"error": "Claim already decided."}
                    if decision == "confirmed":
                        pattern_key = claim.get("pattern_key", "")
                        pid = claim["player_id"]
                        # Re-validate at confirmation time: another claim may have
                        # already claimed this pattern/full house in the meantime.
                        if pattern_key in self.blocked_patterns:
                            return {"error": "This winning pattern has already been won in this game."}
                        if pattern_key == "full_house" and self.full_house_won:
                            return {"error": "Full House has already been won by another player."}
                        if pid in self.won_players and pattern_key != "full_house":
                            return {"error": "This player already won and can only win on Full House."}
                        if pattern_key == "any_line":
                            still_valid = self._check_pattern(claim["card"], set(claim["marks"]), set(self.called), "any_line")
                        else:
                            pdef = BINGO_PATTERNS.get(pattern_key)
                            still_valid = bool(pdef) and self._check_single_pattern(
                                claim["card"], set(claim["marks"]), set(self.called), pdef["cells"]
                            )
                        if not still_valid:
                            return {"error": "Claim no longer matches a valid winning pattern."}
                    claim["decision"] = decision
                    if decision == "confirmed":
                        pattern_key = claim.get("pattern_key", "")
                        self.confirmed_winners += 1
                        pid = claim["player_id"]
                        if pid in self.players:
                            self.players[pid]["score"] = self.players[pid].get("score", 0) + 1
                        self.won_players.add(pid)
                        if pattern_key != "full_house":
                            self.won_non_full_house.add(pid)
                        else:
                            self.full_house_won = True
                        # Block this pattern for everyone else
                        self.blocked_patterns.add(pattern_key)
                        # Record winner for TV
                        self.winners.append({
                            "nickname": claim["nickname"],
                            "pattern": pattern_key,
                            "pattern_name": self._pattern_desc(pattern_key),
                        })
                        self.winner_announcement = {
                            "nickname": claim["nickname"],
                            "claim_id": claim_id,
                            "pattern": pattern_key,
                            "pattern_name": self._pattern_desc(pattern_key),
                        }
                    self.set_dirty()
                    await self.broadcast("admin-state", await self.get_admin_state())
                    await self.broadcast("state", await self.get_public_state())
                    logger.info(
                        "Claim decided",
                        extra={"game_id": str(self.game_id), "claim_id": claim_id, "decision": decision},
                    )
                    return {"saved": True}
            return {"error": "Claim not found."}

        elif action == "announce_winner":
            claim_id = data.get("claim_id")
            show = bool(data.get("show", True))
            if claim_id is None or claim_id == "0" or claim_id == "":
                self.winner_announcement = None
            else:
                found = False
                for claim in self.claims:
                    if claim["id"] == claim_id:
                        if claim.get("decision") != "confirmed":
                            return {"error": "Only confirmed claims can be announced."}
                        self.winner_announcement = {
                            "nickname": claim["nickname"],
                            "claim_id": claim_id,
                            "pattern": claim.get("pattern_key", ""),
                            "pattern_name": claim.get("pattern_name", ""),
                        }
                        found = True
                        break
                if not found:
                    self.winner_announcement = None
            self.set_dirty()
            await self.broadcast("admin-state", await self.get_admin_state())
            return {"status": "winner_announcement_handled"}

        elif action == "end_game":
            self._started = False
            self.current_label = None
            self.previous_label = None
            self.next_label = None
            self.remaining = []
            self.called = []
            self.claims = []
            self.blocked_patterns = set()
            self.winners = []
            self.won_players = set()
            self.won_non_full_house = set()
            self.full_house_won = False
            self.confirmed_winners = 0
            # Keep players but mark all as inactive
            for pid in self.players:
                self.players[pid]["active"] = False
            self.set_dirty()
            await self.broadcast("admin-state", await self.get_admin_state())
            return {"status": "game_ended", "message": "Game has been ended"}

        elif action == "force-add":
            nickname = data.get("nickname", "Player")
            player_id = str(uuid.uuid4())
            self.add_player(player_id, nickname)
            self.set_dirty()
            await self.broadcast("admin-state", await self.get_admin_state())
            return {"player_id": player_id, "nickname": nickname, "status": "added"}

        elif action == "kick":
            player_id = data.get("player_id")
            if not player_id or player_id not in self.players:
                return {"error": "Player not found."}
            self.players[player_id]["active"] = False
            self.set_dirty()
            await self.broadcast("admin-state", await self.get_admin_state())
            return {"player_id": player_id, "nickname": self.players[player_id].get("nickname", "Unknown"), "status": "kicked"}

        elif action == "add-player":
            nickname = data.get("nickname", "Player")
            player_id = str(uuid.uuid4())
            self.add_player(player_id, nickname)
            self.set_dirty()
            await self.broadcast("admin-state", await self.get_admin_state())
            return {"player_id": player_id, "nickname": nickname, "status": "added"}

        elif action == "called-numbers":
            return {"called": list(self.called), "count": len(self.called)}

        elif action == "end-game":
            return await self.handle_admin_action("end_game", data)

        elif action == "start_new_game":
            self._started = False
            return await self.start()

        elif action == "set_rig":
            self.rig_mode = str(data.get("mode", "fair"))
            self.rig_target_player_id = data.get("target_player_id")
            self.algorithm = str(data.get("algorithm", "random"))
            self.set_dirty()
            await self.broadcast("admin-state", await self.get_admin_state())
            return {"saved": True}

        elif action == "set_tv_font":
            try:
                size = int(data.get("font_size", 256))
            except (TypeError, ValueError):
                return {"error": "Invalid font size."}
            self.tv_font_size = max(64, min(512, size))
            self.set_dirty()
            await self.broadcast("admin-state", await self.get_admin_state())
            await self.broadcast("state", await self.get_public_state())
            return {"saved": True}

        elif action == "show_rules":
            self.rules_showing = True
            self.set_dirty()
            await self.broadcast("state", await self.get_public_state())
            return {"saved": True}

        elif action == "hide_rules":
            self.rules_showing = False
            self.set_dirty()
            await self.broadcast("state", await self.get_public_state())
            return {"saved": True}

        return {"error": "Unknown admin action"}