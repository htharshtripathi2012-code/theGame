"""Game Host — multi-game server (Bingo, Tic-Tac-Toe tournament, Whack-a-mole).
Production-grade FastAPI application.
"""
import os
import asyncio
import hashlib
import uuid
import logging
from contextlib import asynccontextmanager
from typing import Optional, List

from fastapi import FastAPI, Request, WebSocket, WebSocketDisconnect, Cookie, Depends, HTTPException, status
from fastapi.responses import HTMLResponse, JSONResponse, StreamingResponse
from fastapi.staticfiles import StaticFiles
from fastapi.middleware.cors import CORSMiddleware
from slowapi import Limiter
from slowapi.util import get_remote_address
from slowapi.errors import RateLimitExceeded
from pydantic import BaseModel, Field

from app.logging_config import setup_logging, get_logger
from app.config import settings
from app.middleware import RequestIDMiddleware
from app.database import init_db, engine, AsyncSessionLocal, db_health_check, close_db
from app.manager import manager as game_manager
from app.auth import (
    hash_pin, create_admin_token, decode_admin_token,
    verify_admin_pin, get_current_admin,
)
from app.events import manager as event_manager

setup_logging(settings.LOG_LEVEL)
logger = get_logger("app")

# Rate limiter
limiter = Limiter(key_func=get_remote_address)


@asynccontextmanager
async def lifespan(app: FastAPI):
    await init_db()
    # Load active games from DB
    async with AsyncSessionLocal() as session:
        await game_manager.load_from_db(session)
    yield
    # Graceful shutdown: close all SSE connections
    for gid, game in list(game_manager.list().items()):
        await event_manager.cleanup_game(str(gid))
        pin = game.config.get("pin")
        if pin:
            await event_manager.cleanup_game(str(pin))
    await close_db()
    logger.info("Application shutdown complete")


app = FastAPI(
    title=settings.APP_NAME,
    version=settings.APP_VERSION,
    lifespan=lifespan,
    docs_url="/docs" if settings.DEBUG else None,
    redoc_url="/redoc" if settings.DEBUG else None,
)

# Middleware
app.add_middleware(RequestIDMiddleware)
app.add_middleware(
    CORSMiddleware,
    allow_origins=[o.strip() for o in settings.CORS_ORIGINS.split(",") if o.strip()] or ["*"],
    allow_credentials=True,
    allow_methods=["GET", "POST", "OPTIONS"],
    allow_headers=["Content-Type", "Authorization", "X-Request-ID"],
)

app.state.limiter = limiter

_BASE_DIR = os.path.dirname(os.path.abspath(__file__))
_TEMPLATE_DIR = os.path.join(_BASE_DIR, "templates")


def _html(name: str) -> HTMLResponse:
    path = os.path.join(_TEMPLATE_DIR, name)
    with open(path, "r") as f:
        return HTMLResponse(content=f.read())


app.mount("/static", StaticFiles(directory=os.path.join(_BASE_DIR, "static")), name="static")


# ---------------------------------------------------------------------------
# Exception handlers
# ---------------------------------------------------------------------------
@app.exception_handler(HTTPException)
async def http_exception_handler(request: Request, exc: HTTPException):
    return JSONResponse(
        status_code=exc.status_code,
        content={"error": exc.detail, "request_id": getattr(request.state, "request_id", "-")},
    )


@app.exception_handler(RateLimitExceeded)
async def rate_limit_handler(request: Request, exc: RateLimitExceeded):
    return JSONResponse(
        status_code=429,
        content={"error": "Rate limit exceeded", "request_id": getattr(request.state, "request_id", "-")},
    )


@app.exception_handler(Exception)
async def unhandled_exception_handler(request: Request, exc: Exception):
    logger.exception("Unhandled exception", extra={"request_id": getattr(request.state, "request_id", "-")})
    return JSONResponse(
        status_code=500,
        content={"error": "Internal server error", "request_id": getattr(request.state, "request_id", "-")},
    )


# ---------------------------------------------------------------------------
# Health checks
# ---------------------------------------------------------------------------
@app.get("/health")
async def health():
    db_ok = await db_health_check()
    return {
        "status": "healthy" if db_ok else "degraded",
        "database": "connected" if db_ok else "disconnected",
        "games_running": len(game_manager.list()),
    }


@app.get("/ready")
async def ready():
    db_ok = await db_health_check()
    if not db_ok:
        raise HTTPException(status_code=503, detail="Database not ready")
    return {"status": "ready"}


@app.get("/live")
async def live():
    return {"status": "alive"}


# ---------------------------------------------------------------------------
# Pages
# ---------------------------------------------------------------------------
@app.get("/", response_class=HTMLResponse)
async def play_page(request: Request):
    return _html("play.html")


@app.get("/tv", response_class=HTMLResponse)
async def tv_page(request: Request):
    return _html("tv.html")


@app.get("/admin", response_class=HTMLResponse)
async def admin_page(request: Request):
    return _html("admin.html")


@app.get("/rules", response_class=HTMLResponse)
async def rules_page(request: Request):
    return _html("rules.html")


@app.get("/game-end", response_class=HTMLResponse)
async def game_end_page(request: Request):
    return _html("game_end.html")


@app.get("/announcer", response_class=HTMLResponse)
async def announcer_page(request: Request):
    return _html("announcer.html")


# ---------------------------------------------------------------------------
# Pydantic models
# ---------------------------------------------------------------------------
class AdminLoginRequest(BaseModel):
    pin: str = Field(..., min_length=1, max_length=64)


class GameCreateRequest(BaseModel):
    type: str = Field(..., pattern="^(bingo|tictactoe|whackamole)$")
    admin_pin: str = Field(default="admin", min_length=1, max_length=64)
    config: Optional[dict] = None


class PlayerJoinRequest(BaseModel):
    nickname: str = Field(..., min_length=1, max_length=40)


class BingoClaimRequest(BaseModel):
    marks: Optional[List[int]] = None


class BingoClaimDecisionRequest(BaseModel):
    claim_id: str
    decision: str = Field(..., pattern="^(confirmed|declined)$")


class BingoAnnounceRequest(BaseModel):
    claim_id: str
    show: bool = True


class BingoRigRequest(BaseModel):
    mode: str = Field(..., pattern="^(fair|rigged)$")
    target_player_id: Optional[str] = None
    algorithm: str = Field(default="random", pattern="^(random|sequential|weighted|rigged)$")


class BingoFontRequest(BaseModel):
    font_size: int = Field(..., ge=64, le=512)


class WhackAMoleWhackRequest(BaseModel):
    hole_index: int = Field(..., ge=0, le=143)


class TicTacToeMoveRequest(BaseModel):
    match_id: str
    position: int = Field(..., ge=0, le=8)


# ---------------------------------------------------------------------------
# Auth
# ---------------------------------------------------------------------------
@app.post("/api/auth/admin-login")
@limiter.limit(settings.RATE_LIMIT_LOGIN)
async def admin_login(request: Request, body: AdminLoginRequest):
    if not verify_admin_pin(body.pin):
        raise HTTPException(status_code=status.HTTP_401_UNAUTHORIZED, detail="Invalid PIN")
    token = create_admin_token()
    max_age = settings.ACCESS_TOKEN_EXPIRE_MINUTES * 60
    return JSONResponse(
        content={"redirect": "/admin", "token": token},
        headers={"Set-Cookie": f"gamehost_admin={token}; Path=/; HttpOnly; SameSite=Lax; Max-Age={max_age}"},
    )


@app.post("/api/auth/admin-logout")
async def admin_logout():
    response = JSONResponse(content={"ok": True})
    response.set_cookie("gamehost_admin", "", max_age=0, path="/")
    return response


# ---------------------------------------------------------------------------
# Auth dependency (inline to avoid circular import)
# ---------------------------------------------------------------------------
async def require_admin_dep(
    authorization: Optional[str] = None,
    session_token: Optional[str] = Cookie(None, alias="gamehost_admin"),
) -> dict:
    token = None
    if authorization and authorization.startswith("Bearer "):
        token = authorization[len("Bearer "):]
    elif session_token:
        token = session_token
    if not token:
        raise HTTPException(status_code=status.HTTP_401_UNAUTHORIZED, detail="Not authenticated")
    payload = decode_admin_token(token)
    if not payload:
        raise HTTPException(status_code=status.HTTP_401_UNAUTHORIZED, detail="Invalid or expired token")
    return payload


# ---------------------------------------------------------------------------
# Game management
# ---------------------------------------------------------------------------
@app.post("/api/games")
async def create_game(body: GameCreateRequest, admin=Depends(require_admin_dep)):
    async with AsyncSessionLocal() as session:
        game = await game_manager.create(body.type, hash_pin(body.admin_pin), body.config, db=session)
        await session.commit()
    return {
        "id": str(game.game_id),
        "pin": game.config.get("pin"),
        "type": body.type,
        "status": "lobby",
    }


@app.get("/api/games")
async def list_games(admin=Depends(require_admin_dep)):
    out = []
    for gid, game in game_manager.list().items():
        gtype = game.__class__.__name__.replace("Game", "").replace("Tournament", "").lower()
        out.append({
            "id": gid,
            "pin": game.config.get("pin"),
            "type": gtype,
            "status": "active" if getattr(game, "_started", False)
            or getattr(game, "round_active", False)
            or getattr(game, "tournament_finished", False)
            else "lobby",
        })
    return {"games": out}


# ---------------------------------------------------------------------------
# Bingo endpoints
# ---------------------------------------------------------------------------
@app.post("/api/bingo/{game_id}/start")
async def bingo_start(game_id: str, admin=Depends(require_admin_dep)):
    game = game_manager.get_by_pin(game_id)
    if not game:
        raise HTTPException(status_code=404, detail="Game not found")
    result = await game.start()
    async with AsyncSessionLocal() as session:
        await game_manager.save_game_state(game, session)
    return result


@app.post("/api/bingo/{game_id}/draw")
async def bingo_draw(game_id: str, admin=Depends(require_admin_dep)):
    game = game_manager.get_by_pin(game_id)
    if not game:
        raise HTTPException(status_code=404, detail="Game not found")
    result = await game.draw_number()
    if "error" in result:
        raise HTTPException(status_code=409, detail=result["error"])
    async with AsyncSessionLocal() as session:
        await game_manager.save_game_state(game, session)
    return result


@app.post("/api/whackamole/{game_id}/join")
async def whackamole_join(game_id: str, body: PlayerJoinRequest):
    game = game_manager.get_by_pin(game_id)
    if not game:
        raise HTTPException(status_code=404, detail="Game not found")
    player_id = str(uuid.uuid4())
    token = hashlib.sha256(f"{player_id}:{game_id}:{uuid.uuid4()}".encode()).hexdigest()
    result = await game.join_player(player_id, body.nickname, token=token)
    result["token"] = token
    response = JSONResponse(content=result)
    response.set_cookie(f"gamehost_player_{game_id}", token, path="/", httponly=True, samesite="Lax", max_age=60*60*24*7)
    async with AsyncSessionLocal() as session:
        await game_manager.save_game_state(game, session)
    return response


@app.post("/api/tictactoe/{game_id}/join")
async def tictactoe_join(game_id: str, body: PlayerJoinRequest):
    game = game_manager.get_by_pin(game_id)
    if not game:
        raise HTTPException(status_code=404, detail="Game not found")
    player_id = str(uuid.uuid4())
    token = hashlib.sha256(f"{player_id}:{game_id}:{uuid.uuid4()}".encode()).hexdigest()
    result = await game.join_player(player_id, body.nickname, token=token)
    result["token"] = token
    response = JSONResponse(content=result)
    response.set_cookie(f"gamehost_player_{game_id}", token, path="/", httponly=True, samesite="Lax", max_age=60*60*24*7)
    async with AsyncSessionLocal() as session:
        await game_manager.save_game_state(game, session)
    return response


@app.post("/api/bingo/{game_id}/join")
async def bingo_join(game_id: str, body: PlayerJoinRequest):
    game = game_manager.get_by_pin(game_id)
    if not game:
        raise HTTPException(status_code=404, detail="Game not found")
    player_id = str(uuid.uuid4())
    token = hashlib.sha256(f"{player_id}:{game_id}:{uuid.uuid4()}".encode()).hexdigest()
    result = await game.join_player(player_id, body.nickname, token=token)
    result["token"] = token
    response = JSONResponse(content=result)
    response.set_cookie(f"gamehost_player_{game_id}", token, path="/", httponly=True, samesite="Lax", max_age=60*60*24*7)
    async with AsyncSessionLocal() as session:
        await game_manager.save_game_state(game, session)
    return response


@app.post("/api/bingo/{game_id}/mark")
async def bingo_mark(game_id: str, body: BingoClaimRequest, request: Request):
    game = game_manager.get_by_pin(game_id)
    if not game:
        raise HTTPException(status_code=404, detail="Game not found")
    cookie_name = f"gamehost_player_{game_id}"
    token = request.cookies.get(cookie_name)
    if not token:
        raise HTTPException(status_code=401, detail="Player session not found")
    result = await game.handle_player_action(token, "mark", {"number": body.marks[0] if body.marks else None})
    if "error" in result:
        raise HTTPException(status_code=400, detail=result["error"])
    async with AsyncSessionLocal() as session:
        await game_manager.save_game_state(game, session)
    return result


@app.post("/api/bingo/{game_id}/claim")
async def bingo_claim(game_id: str, body: BingoClaimRequest, request: Request):
    game = game_manager.get_by_pin(game_id)
    if not game:
        raise HTTPException(status_code=404, detail="Game not found")
    cookie_name = f"gamehost_player_{game_id}"
    token = request.cookies.get(cookie_name)
    if not token:
        raise HTTPException(status_code=401, detail="Player session not found")
    result = await game.handle_player_action(token, "claim", {"marks": body.marks or []})
    if "error" in result:
        if result.get("rejected"):
            # Rejected claim — return 200 so client can show a popup
            async with AsyncSessionLocal() as session:
                await game_manager.save_game_state(game, session)
            return result
        status_code = 409 if result.get("already_claimed") else 400
        raise HTTPException(status_code=status_code, detail=result["error"])
    async with AsyncSessionLocal() as session:
        await game_manager.save_game_state(game, session)
    return result


@app.post("/api/bingo/{game_id}/claim-decision")
async def bingo_claim_decision(game_id: str, body: BingoClaimDecisionRequest, admin=Depends(require_admin_dep)):
    game = game_manager.get_by_pin(game_id)
    if not game:
        raise HTTPException(status_code=404, detail="Game not found")
    result = await game.handle_admin_action("decide_claim", {
        "claim_id": body.claim_id,
        "decision": body.decision,
    })
    if "error" in result:
        raise HTTPException(status_code=400, detail=result["error"])
    async with AsyncSessionLocal() as session:
        await game_manager.save_game_state(game, session)
    return result


@app.post("/api/bingo/{game_id}/announce")
async def bingo_announce(game_id: str, body: BingoAnnounceRequest, admin=Depends(require_admin_dep)):
    game = game_manager.get_by_pin(game_id)
    if not game:
        raise HTTPException(status_code=404, detail="Game not found")
    result = await game.handle_admin_action("announce_winner", {
        "claim_id": body.claim_id,
        "show": body.show,
    })
    if "error" in result:
        raise HTTPException(status_code=400, detail=result["error"])
    async with AsyncSessionLocal() as session:
        await game_manager.save_game_state(game, session)
    return result


@app.post("/api/bingo/{game_id}/new-game")
async def bingo_new_game(game_id: str, admin=Depends(require_admin_dep)):
    game = game_manager.get_by_pin(game_id)
    if not game:
        raise HTTPException(status_code=404, detail="Game not found")
    result = await game.handle_admin_action("start_new_game", {})
    async with AsyncSessionLocal() as session:
        await game_manager.save_game_state(game, session)
    return result


@app.post("/api/bingo/{game_id}/rig")
async def bingo_rig(game_id: str, body: BingoRigRequest, admin=Depends(require_admin_dep)):
    game = game_manager.get_by_pin(game_id)
    if not game:
        raise HTTPException(status_code=404, detail="Game not found")
    result = await game.handle_admin_action("set_rig", {
        "mode": body.mode,
        "target_player_id": body.target_player_id,
        "algorithm": body.algorithm,
    })
    async with AsyncSessionLocal() as session:
        await game_manager.save_game_state(game, session)
    return result


@app.post("/api/bingo/{game_id}/tv-font")
async def bingo_tv_font(game_id: str, body: BingoFontRequest, admin=Depends(require_admin_dep)):
    game = game_manager.get_by_pin(game_id)
    if not game:
        raise HTTPException(status_code=404, detail="Game not found")
    result = await game.handle_admin_action("set_tv_font", {"font_size": body.font_size})
    async with AsyncSessionLocal() as session:
        await game_manager.save_game_state(game, session)
    return result


@app.post("/api/bingo/{game_id}/show-rules")
async def bingo_show_rules(game_id: str, admin=Depends(require_admin_dep)):
    game = game_manager.get_by_pin(game_id)
    if not game:
        raise HTTPException(status_code=404, detail="Game not found")
    result = await game.handle_admin_action("show_rules", {})
    async with AsyncSessionLocal() as session:
        await game_manager.save_game_state(game, session)
    return result


@app.post("/api/bingo/{game_id}/hide-rules")
async def bingo_hide_rules(game_id: str, admin=Depends(require_admin_dep)):
    game = game_manager.get_by_pin(game_id)
    if not game:
        raise HTTPException(status_code=404, detail="Game not found")
    result = await game.handle_admin_action("hide_rules", {})
    async with AsyncSessionLocal() as session:
        await game_manager.save_game_state(game, session)
    return result


# ---------------------------------------------------------------------------
# Number lookup: check which numbers have been called
# ---------------------------------------------------------------------------
@app.get("/api/bingo/{game_id}/called-numbers")
async def bingo_called_numbers(game_id: str, admin=Depends(require_admin_dep)):
    game = game_manager.get_by_pin(game_id)
    if not game:
        raise HTTPException(status_code=404, detail="Game not found")
    called = game.called if hasattr(game, "called") else []
    return {"called": called, "count": len(called)}


# ---------------------------------------------------------------------------
# End current game
# ---------------------------------------------------------------------------
@app.post("/api/bingo/{game_id}/end")
async def bingo_end_game(game_id: str, admin=Depends(require_admin_dep)):
    game = game_manager.get_by_pin(game_id)
    if not game:
        raise HTTPException(status_code=404, detail="Game not found")
    result = await game.handle_admin_action("end_game", {})
    async with AsyncSessionLocal() as session:
        await game_manager.save_game_state(game, session)
    return {"status": "game_ended", "message": result.get("message", "Game ended")}


# ---------------------------------------------------------------------------
# Force add a player to the game
# ---------------------------------------------------------------------------
@app.post("/api/bingo/{game_id}/force-add")
async def bingo_force_add_player(game_id: str, body: dict, admin=Depends(require_admin_dep)):
    game = game_manager.get_by_pin(game_id)
    if not game:
        raise HTTPException(status_code=404, detail="Game not found")
    nickname = body.get("nickname", "Player")
    player_id = str(uuid.uuid4())
    game.add_player(player_id, nickname)
    async with AsyncSessionLocal() as session:
        await game_manager.save_game_state(game, session)
    return {"player_id": player_id, "nickname": nickname, "status": "added"}


# ---------------------------------------------------------------------------
# Kick a player from the game
# ---------------------------------------------------------------------------
@app.post("/api/bingo/{game_id}/kick")
async def bingo_kick_player(game_id: str, body: dict, admin=Depends(require_admin_dep)):
    game = game_manager.get_by_pin(game_id)
    if not game:
        raise HTTPException(status_code=404, detail="Game not found")
    player_id = body.get("player_id")
    if not player_id:
        raise HTTPException(status_code=400, detail="player_id is required")
    player = game.players.get(player_id)
    if not player:
        raise HTTPException(status_code=400, detail="Player not found")
    # Mark player as inactive instead of removing
    game.players[player_id]["active"] = False
    async with AsyncSessionLocal() as session:
        await game_manager.save_game_state(game, session)
    return {"player_id": player_id, "nickname": player.get("nickname", "Unknown"), "status": "kicked"}


# ---------------------------------------------------------------------------
# SSE streams
# ---------------------------------------------------------------------------
@app.get("/api/stream/{game_id}")
async def sse_stream(game_id: str, request: Request):
    game = game_manager.get_by_pin(game_id)
    if not game:
        raise HTTPException(status_code=404, detail="Game not found")
    queue: asyncio.Queue = asyncio.Queue()
    await event_manager.add_sse(game_id, queue)

    async def event_publisher():
        try:
            while True:
                if await request.is_disconnected():
                    break
                try:
                    payload = await asyncio.wait_for(queue.get(), timeout=30)
                    yield payload
                except asyncio.TimeoutError:
                    yield ": ping\n\n"
        finally:
            await event_manager.remove_sse(game_id, queue)

    return StreamingResponse(event_publisher(), media_type="text/event-stream")


# ---------------------------------------------------------------------------
# Whack-a-mole endpoints
# ---------------------------------------------------------------------------
@app.post("/api/whackamole/{game_id}/whack")
async def whackamole_whack(game_id: str, body: WhackAMoleWhackRequest, request: Request):
    game = game_manager.get_by_pin(game_id)
    if not game:
        raise HTTPException(status_code=404, detail="Game not found")
    cookie_name = f"gamehost_player_{game_id}"
    token = request.cookies.get(cookie_name)
    if not token:
        raise HTTPException(status_code=401, detail="Player session not found")
    player_id = game.resolve_token(token)
    if not player_id:
        raise HTTPException(status_code=401, detail="Player session not found. Please rejoin the game.")
    result = await game.handle_player_action(player_id, "whack", {"hole_index": body.hole_index})
    if "error" in result:
        raise HTTPException(status_code=400, detail=result["error"])
    async with AsyncSessionLocal() as session:
        await game_manager.save_game_state(game, session)
    return result


@app.post("/api/whackamole/{game_id}/start-round")
async def whackamole_start(game_id: str, admin=Depends(require_admin_dep)):
    game = game_manager.get_by_pin(game_id)
    if not game:
        raise HTTPException(status_code=404, detail="Game not found")
    result = await game.handle_admin_action("start_round", {})
    async with AsyncSessionLocal() as session:
        await game_manager.save_game_state(game, session)
    return result


@app.post("/api/whackamole/{game_id}/stop-round")
async def whackamole_stop(game_id: str, admin=Depends(require_admin_dep)):
    game = game_manager.get_by_pin(game_id)
    if not game:
        raise HTTPException(status_code=404, detail="Game not found")
    result = await game.handle_admin_action("stop_round", {})
    async with AsyncSessionLocal() as session:
        await game_manager.save_game_state(game, session)
    return result


# ---------------------------------------------------------------------------
# Tic-tac-toe endpoints
# ---------------------------------------------------------------------------
@app.post("/api/tictactoe/{game_id}/start")
async def tictactoe_start(game_id: str, admin=Depends(require_admin_dep)):
    game = game_manager.get_by_pin(game_id)
    if not game:
        raise HTTPException(status_code=404, detail="Game not found")
    result = await game.start()
    if "error" in result:
        raise HTTPException(status_code=400, detail=result["error"])
    async with AsyncSessionLocal() as session:
        await game_manager.save_game_state(game, session)
    return result


@app.post("/api/tictactoe/{game_id}/reset")
async def tictactoe_reset(game_id: str, admin=Depends(require_admin_dep)):
    game = game_manager.get_by_pin(game_id)
    if not game:
        raise HTTPException(status_code=404, detail="Game not found")
    result = await game.handle_admin_action("reset_tournament", {})
    async with AsyncSessionLocal() as session:
        await game_manager.save_game_state(game, session)
    return result


@app.post("/api/tictactoe/{game_id}/move")
async def tictactoe_move(game_id: str, body: TicTacToeMoveRequest, request: Request):
    game = game_manager.get_by_pin(game_id)
    if not game:
        raise HTTPException(status_code=404, detail="Game not found")
    cookie_name = f"gamehost_player_{game_id}"
    token = request.cookies.get(cookie_name)
    if not token:
        raise HTTPException(status_code=401, detail="Player session not found")
    player_id = game.resolve_token(token)
    if not player_id:
        raise HTTPException(status_code=401, detail="Player session not found. Please rejoin the game.")
    result = await game.handle_player_action(player_id, "move", {
        "match_id": body.match_id,
        "position": body.position,
    })
    if "error" in result:
        raise HTTPException(status_code=400, detail=result["error"])
    async with AsyncSessionLocal() as session:
        await game_manager.save_game_state(game, session)
    return result


# ---------------------------------------------------------------------------
# Admin / public state
# ---------------------------------------------------------------------------
@app.get("/api/admin/state/{game_id}")
async def admin_state(game_id: str, admin=Depends(require_admin_dep)):
    game = game_manager.get_by_pin(game_id)
    if not game:
        raise HTTPException(status_code=404, detail="Game not found")
    return await game.get_admin_state()


@app.get("/api/admin/public/{game_id}")
async def public_state(game_id: str):
    game = game_manager.get_by_pin(game_id)
    if not game:
        raise HTTPException(status_code=404, detail="Game not found")
    return await game.get_public_state()


# ---------------------------------------------------------------------------
# WebSocket
# ---------------------------------------------------------------------------
@app.websocket("/ws/{game_id}")
async def websocket_endpoint(websocket: WebSocket, game_id: str):
    await websocket.accept()
    game = game_manager.get_by_pin(game_id)
    if not game:
        await websocket.close(code=4004)
        return
    await event_manager.add_ws(game_id, websocket)
    try:
        while True:
            await websocket.receive_text()
    except WebSocketDisconnect:
        pass
    finally:
        await event_manager.remove_ws(game_id, websocket)
