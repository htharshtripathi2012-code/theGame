"""SQLAlchemy models for game state persistence."""
import uuid
import json
from datetime import datetime
from typing import Optional, List, Any
from sqlalchemy import (
    String, Integer, Boolean, DateTime, Text, ForeignKey, Enum as SAEnum, UniqueConstraint
)
from sqlalchemy.orm import Mapped, mapped_column, relationship
from sqlalchemy.dialects.postgresql import UUID as PG_UUID
from app.database import Base
import enum


class GameType(str, enum.Enum):
    bingo = "bingo"
    tictactoe = "tictactoe"
    whackamole = "whackamole"


class GameStatus(str, enum.Enum):
    lobby = "lobby"
    active = "active"
    finished = "finished"


class Game(Base):
    __tablename__ = "games"

    id: Mapped[str] = mapped_column(PG_UUID(as_uuid=True), primary_key=True, default=uuid.uuid4)
    type: Mapped[GameType] = mapped_column(SAEnum(GameType), nullable=False)
    status: Mapped[GameStatus] = mapped_column(SAEnum(GameStatus), default=GameStatus.lobby)
    admin_pin_hash: Mapped[str] = mapped_column(String(255), nullable=False)
    created_at: Mapped[datetime] = mapped_column(DateTime, default=datetime.utcnow)
    started_at: Mapped[Optional[datetime]] = mapped_column(DateTime, nullable=True)
    finished_at: Mapped[Optional[datetime]] = mapped_column(DateTime, nullable=True)
    config_json: Mapped[Optional[str]] = mapped_column(Text, nullable=True)
    state_json: Mapped[Optional[str]] = mapped_column(Text, nullable=True)
    tv_font_size: Mapped[int] = mapped_column(Integer, default=256)
    winner_count: Mapped[int] = mapped_column(Integer, default=0)

    players: Mapped[List["Player"]] = relationship(
        back_populates="game", cascade="all, delete-orphan", passive_deletes=True
    )
    claims: Mapped[List["Claim"]] = relationship(
        back_populates="game", cascade="all, delete-orphan", passive_deletes=True
    )
    matches: Mapped[List["TicTacToeMatch"]] = relationship(
        back_populates="game", cascade="all, delete-orphan", passive_deletes=True
    )

    def get_config(self) -> dict:
        if self.config_json:
            return json.loads(self.config_json)
        return {}

    def set_config(self, config: dict) -> None:
        self.config_json = json.dumps(config)

    def get_state(self) -> dict:
        if self.state_json:
            return json.loads(self.state_json)
        return {}

    def set_state(self, state: dict) -> None:
        self.state_json = json.dumps(state)


class Player(Base):
    __tablename__ = "players"

    id: Mapped[str] = mapped_column(PG_UUID(as_uuid=True), primary_key=True, default=uuid.uuid4)
    game_id: Mapped[str] = mapped_column(
        ForeignKey("games.id", ondelete="CASCADE"), nullable=False, index=True
    )
    nickname: Mapped[str] = mapped_column(String(80), nullable=False)
    token_hash: Mapped[str] = mapped_column(String(255), nullable=False, index=True)
    active: Mapped[bool] = mapped_column(Boolean, default=True)
    joined_at: Mapped[datetime] = mapped_column(DateTime, default=datetime.utcnow)
    last_active_at: Mapped[Optional[datetime]] = mapped_column(DateTime, nullable=True)
    score: Mapped[int] = mapped_column(Integer, default=0)
    state_json: Mapped[Optional[str]] = mapped_column(Text, nullable=True)

    game: Mapped["Game"] = relationship(back_populates="players")
    claims: Mapped[List["Claim"]] = relationship(back_populates="player", cascade="all, delete-orphan")

    def get_state(self) -> dict:
        if self.state_json:
            return json.loads(self.state_json)
        return {}

    def set_state(self, state: dict) -> None:
        self.state_json = json.dumps(state)


class Claim(Base):
    __tablename__ = "claims"

    id: Mapped[str] = mapped_column(PG_UUID(as_uuid=True), primary_key=True, default=uuid.uuid4)
    game_id: Mapped[str] = mapped_column(
        ForeignKey("games.id", ondelete="CASCADE"), nullable=False, index=True
    )
    player_id: Mapped[str] = mapped_column(
        ForeignKey("players.id", ondelete="CASCADE"), nullable=False, index=True
    )
    decision: Mapped[Optional[str]] = mapped_column(String(20), nullable=True)
    announced: Mapped[bool] = mapped_column(Boolean, default=False)
    created_at: Mapped[datetime] = mapped_column(DateTime, default=datetime.utcnow)
    claim_json: Mapped[str] = mapped_column(Text, nullable=False)

    game: Mapped["Game"] = relationship(back_populates="claims")
    player: Mapped["Player"] = relationship(back_populates="claims")

    __table_args__ = (
        UniqueConstraint("game_id", "player_id", name="uq_one_claim_per_player_per_game"),
    )

    def get_claim(self) -> dict:
        return json.loads(self.claim_json)

    def set_claim(self, claim: dict) -> None:
        self.claim_json = json.dumps(claim)


class TicTacToeMatch(Base):
    __tablename__ = "tictactoe_matches"

    id: Mapped[str] = mapped_column(PG_UUID(as_uuid=True), primary_key=True, default=uuid.uuid4)
    game_id: Mapped[str] = mapped_column(
        ForeignKey("games.id", ondelete="CASCADE"), nullable=False, index=True
    )
    round_number: Mapped[int] = mapped_column(Integer, nullable=False)
    match_number: Mapped[int] = mapped_column(Integer, nullable=False)
    player1_id: Mapped[str] = mapped_column(ForeignKey("players.id"), nullable=False, index=True)
    player2_id: Mapped[str] = mapped_column(ForeignKey("players.id"), nullable=False, index=True)
    winner_id: Mapped[Optional[str]] = mapped_column(ForeignKey("players.id"), nullable=True)
    status: Mapped[str] = mapped_column(String(20), default="pending", index=True)
    board_json: Mapped[str] = mapped_column(Text, default='""')
    p1_wins: Mapped[int] = mapped_column(Integer, default=0)
    p2_wins: Mapped[int] = mapped_column(Integer, default=0)
    current_turn_id: Mapped[Optional[str]] = mapped_column(ForeignKey("players.id"), nullable=True)
    move_deadline: Mapped[Optional[datetime]] = mapped_column(DateTime, nullable=True)
    rogue_forfeit_id: Mapped[Optional[str]] = mapped_column(ForeignKey("players.id"), nullable=True)
    created_at: Mapped[datetime] = mapped_column(DateTime, default=datetime.utcnow)
    finished_at: Mapped[Optional[datetime]] = mapped_column(DateTime, nullable=True)

    game: Mapped["Game"] = relationship(back_populates="matches")

    def get_board(self) -> list:
        return json.loads(self.board_json)

    def set_board(self, board: list) -> None:
        self.board_json = json.dumps(board)
