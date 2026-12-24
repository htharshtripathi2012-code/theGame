"""Entry point for the Game Host server."""
import os
import uvicorn
from app.main import app

if __name__ == "__main__":
    reload = os.getenv("DEBUG", "false").lower() == "true"
    uvicorn.run(
        "app.main:app",
        host="0.0.0.0",
        port=int(os.getenv("PORT", "33169")),
        reload=reload,
        log_level=os.getenv("LOG_LEVEL", "info").lower(),
        workers=1 if reload else int(os.getenv("WORKERS", "1")),
    )
