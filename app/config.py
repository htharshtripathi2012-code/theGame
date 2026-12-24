"""Application configuration with validation."""
from pydantic import Field, field_validator
from pydantic_settings import BaseSettings


class Settings(BaseSettings):
    # --- Server ---
    APP_NAME: str = "Game Host"
    APP_VERSION: str = "2.0.0"
    HOST: str = "0.0.0.0"
    PORT: int = 33169
    DEBUG: bool = False
    LOG_LEVEL: str = "INFO"

    # --- Security ---
    SECRET_KEY: str = Field(default="change-me-in-production", min_length=32)
    ADMIN_PIN: str = Field(default="admin", min_length=1, max_length=64)
    ALGORITHM: str = "HS256"
    ACCESS_TOKEN_EXPIRE_MINUTES: int = 60 * 24 * 7  # 7 days

    # --- CORS ---
    CORS_ORIGINS: str = "*"

    # --- Database ---
    DATABASE_URL: str = "sqlite+aiosqlite:///./data/gamehost.sqlite"

    # --- Rate limiting ---
    RATE_LIMIT_ENABLED: bool = True
    RATE_LIMIT_LOGIN: str = "10/minute"
    RATE_LIMIT_API: str = "100/minute"

    # --- TV font scaling ---
    TV_FONT_MIN: int = 64
    TV_FONT_MAX: int = 512
    TV_FONT_DEFAULT: int = 256
    TV_FONT_STEP: int = 32

    # --- Game defaults ---
    BINGO_WINNER_LIMIT: int = 5
    WHACKAMOLE_ROUND_MINUTES: int = 60
    TICTACTOE_WINS_NEEDED: int = 3
    TICTACTOE_MOVE_TIMEOUT_SECONDS: int = 60

    class Config:
        env_file = ".env"
        env_file_encoding = "utf-8"
        case_sensitive = True

    @field_validator("SECRET_KEY")
    @classmethod
    def _validate_secret_key(cls, v: str) -> str:
        if v == "change-me-in-production":
            import warnings
            warnings.warn(
                "Using default SECRET_KEY. Set SECRET_KEY environment variable for production.",
                stacklevel=2,
            )
        return v

    @field_validator("PORT")
    @classmethod
    def _validate_port(cls, v: int) -> int:
        if not (1 <= v <= 65535):
            raise ValueError("PORT must be between 1 and 65535")
        return v


settings = Settings()
