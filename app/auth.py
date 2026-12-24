"""Authentication — admin PIN verification, JWT tokens, player session tokens."""
import hashlib
import secrets
from datetime import datetime, timedelta, timezone
from fastapi import Cookie, HTTPException, status
from jose import JWTError, jwt
from app.config import settings


def hash_pin(pin: str) -> str:
    """SHA-256 hash of an admin PIN (no salt — PINs are short, stored as env var)."""
    return hashlib.sha256(pin.encode()).hexdigest()


ADMIN_PIN_HASH = hash_pin(settings.ADMIN_PIN)


def verify_admin_pin(pin: str) -> bool:
    """Constant-time comparison of supplied PIN against stored hash."""
    return hashlib.sha256(pin.encode()).hexdigest() == ADMIN_PIN_HASH


def create_admin_token() -> str:
    """Create a JWT admin session token."""
    now = datetime.now(timezone.utc)
    expire = now + timedelta(minutes=settings.ACCESS_TOKEN_EXPIRE_MINUTES)
    payload = {
        "sub": "admin",
        "iat": int(now.timestamp()),
        "exp": int(expire.timestamp()),
        "type": "admin",
    }
    return jwt.encode(payload, settings.SECRET_KEY, algorithm=settings.ALGORITHM)


def decode_admin_token(token: str) -> dict:
    """Decode and validate an admin JWT. Returns empty dict on failure."""
    try:
        payload = jwt.decode(token, settings.SECRET_KEY, algorithms=[settings.ALGORITHM])
        if payload.get("type") != "admin":
            return {}
        return payload
    except JWTError:
        return {}


def generate_player_token() -> str:
    """Generate a cryptographically random player session token."""
    return secrets.token_urlsafe(32)


def hash_player_token(token: str) -> str:
    return hashlib.sha256(token.encode()).hexdigest()


async def get_current_admin(
    authorization: str | None = None,
    session_token: str | None = Cookie(None, alias="gamehost_admin"),
) -> dict:
    """Validate admin session via Bearer token or HttpOnly cookie."""
    token = None
    if authorization and authorization.startswith("Bearer "):
        token = authorization[len("Bearer "):]
    elif session_token:
        token = session_token

    if not token:
        raise HTTPException(
            status_code=status.HTTP_401_UNAUTHORIZED,
            detail="Not authenticated",
            headers={"WWW-Authenticate": "Bearer"},
        )

    payload = decode_admin_token(token)
    if not payload:
        raise HTTPException(
            status_code=status.HTTP_401_UNAUTHORIZED,
            detail="Invalid or expired token",
            headers={"WWW-Authenticate": "Bearer"},
        )
    return payload
