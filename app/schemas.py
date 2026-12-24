from pydantic import BaseModel
from typing import Optional, List, Any, Dict
from datetime import datetime
from uuid import UUID
import enum


# --- Generic ---
class Message(BaseModel):
    detail: str


# --- Auth ---
class AdminLogin(BaseModel):
    pin: str


class AdminLoginResponse(BaseModel):
    redirect: str
    token: str


# --- Game management ---
class GameCreate(BaseModel):
    type: str  # bingo, tictactoe, whackamole
    admin_pin: str
    config: Optional[dict] = None


class GameResponse(BaseModel):
    id: UUID
    type: str
    status: str
    created_at: datetime

    class Config:
        from_attributes = True


# --- Player ---
class PlayerJoin(BaseModel):
    nickname: str


class PlayerResponse(BaseModel):
    id: UUID
    nickname: str
    active: bool
    score: int

    class Config:
        from_attributes = True


# --- Bingo ---
class BingoDrawRequest(BaseModel):
    pass


class BingoClaimRequest(BaseModel):
    pass


class BingoClaimDecision(BaseModel):
    claim_id: UUID
    decision: str  # confirmed | declined


class BingoAnnounce(BaseModel):
    claim_id: UUID
    show: bool


# --- Tic-Tac-Toe ---
class TicTacToeMove(BaseModel):
    match_id: UUID
    position: int  # 0-8


# --- Whack-a-mole ---
class WhackAMoleWhack(BaseModel):
    hole_index: int  # 0-143


# --- Admin ---
class RigMode(str, enum.Enum):
    fair = "fair"
    rigged = "rigged"


class AdminRigRequest(BaseModel):
    game_id: UUID
    mode: RigMode
    target_player_id: Optional[UUID] = None


class TVFontRequest(BaseModel):
    game_id: UUID
    font_size: int
