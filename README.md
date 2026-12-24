# Game Host — Production-Grade Multi-Game Server

A Python-based multi-game host that replaces the old C++/Qt Bingo Caller.
Host **Bingo**, **Tic-Tac-Toe Tournament**, and **Whack-a-mole** from a single
web application. Runs locally or on a k3s cluster.

```
http://<host>:33169/        → Play (player landing + game view)
http://<host>:33169/tv      → TV page (public display)
http://<host>:33169/admin   → Admin page (PIN-protected)
http://<host>:33169/rules   → Game rules
http://<host>:33169/health  → Health check
http://<host>:33169/ready   → Readiness check
http://<host>:33169/live    → Liveness check
```

## Quick Start — Docker Compose (single Linux server)

```sh
cd /home/hydrogen/Work/bingo

# 1. Copy the env example and edit secrets
cp .env.example .env
# Edit .env: set ADMIN_PIN, SECRET_KEY, POSTGRES_PASSWORD to strong values

# 2. Start the stack (PostgreSQL + Game Host)
docker compose up -d --build

# 3. Open the app
open http://localhost:33169/
# Admin page: http://localhost:33169/admin  (default PIN: admin)
# TV page:    http://localhost:33169/tv
# Health:     http://localhost:33169/health
```

### Useful Docker Compose commands

| Task | Command |
|------|---------|
| Start stack | `docker compose up -d --build` |
| Stop stack | `docker compose down` |
| View logs (all) | `docker compose logs -f` |
| View logs (gamehost only) | `docker compose logs -f gamehost` |
| View logs (db only) | `docker compose logs -f db` |
| Restart gamehost | `docker compose restart gamehost` |
| Update & rebuild | `docker compose pull && docker compose up -d --build` |
| Remove stack + data | `docker compose down -v` |

Open `http://localhost:33169/`. Default admin PIN is `admin` (change it in `.env`).

## Quick Start — Local (no Docker)

```sh
cd /home/hydrogen/Work/bingo

# 1. Create venv and install dependencies
python3 -m venv .venv
source .venv/bin/activate
pip install -e .

# 2. Configure (optional)
cp .env.example .env
# Edit .env to set ADMIN_PIN, SECRET_KEY, DATABASE_URL

# 3. Run
python game_host.py

# Or use the convenience script
./start.sh
```

Open `http://localhost:33169/`. Default admin PIN is `admin`.

## Games

### Bingo
- Admin draws numbers from a shuffled range (default 1–75).
- Players get random cards; center cell is free.
- Players click numbers on their card to mark them.
- **Valid lines:** any row, any column, or top-left→bottom-right diagonal.
  - Bottom-left→top-right diagonal is **removed** per house rules.
- Each player may submit **one claim per round**. Repeat clicks are blocked
  with the disclaimer: *"You have already submitted a claim."*
- Claims are validated: only marked numbers that have been called count.
- Game ends after **5 confirmed winners**. Admin can then start a new game.
- **Rig mode:** Admin can bias number draws toward a chosen player, or keep it
  fair. Draw algorithms: `random`, `sequential`, `weighted`, `rigged`.
- **TV font:** Admin can scale the TV number size (slider on admin page).
- **Rules:** Admin can show/hide rules on the TV page. Players can view rules
  from their game page.

### Tic-Tac-Toe Tournament (March Madness)
- Flexible single-elimination bracket based on player count (byes for odd numbers).
- Each match is **first to 3 wins** (best-of-5).
- Rounds **auto-advance** — admin does nothing.
- **Rogue player handling:** if a player doesn't move within 60 seconds, they
  forfeit and their opponent advances.
- TV shows the full bracket.

### Whack-a-mole
- 12×12 grid (144 holes) on each player's screen.
- Moles pop up at random. Click them as fast as you can.
- **1 point** per whack. **3 points** if you are the **first** to hit a mole.
- Round lasts **60 minutes**.
- TV shows only the **round winner** (not a full scoreboard).

## Configuration

Environment variables (in `.env` or passed directly):

| Variable | Default | Description |
|---|---|---|
| `ADMIN_PIN` | `admin` | Admin login PIN |
| `SECRET_KEY` | `change-me-...` | JWT signing key (min 32 chars) |
| `DATABASE_URL` | `sqlite+aiosqlite:///./data/gamehost.sqlite` | DB connection string |
| `DEBUG` | `false` | Debug mode (enables docs) |
| `LOG_LEVEL` | `INFO` | Logging level |
| `CORS_ORIGINS` | `*` | Allowed CORS origins |
| `RATE_LIMIT_LOGIN` | `10/minute` | Login rate limit |
| `RATE_LIMIT_API` | `100/minute` | API rate limit |
| `PORT` | `33169` | HTTP listen port |

For production (k3s), use PostgreSQL:

```sh
export DATABASE_URL="postgresql+asyncpg://user:pass@host:5432/db"
```

## Deployment

### Docker (local)

```sh
docker-compose up --build
# Visit http://localhost:33169
```

### k3s (production)

See `k8s/README.md` for the full k3s deployment guide. Summary:

```sh
# Build and load image
docker build -t gamehost:latest .
docker save gamehost:latest -o gamehost.tar
sudo k3s ctr images import gamehost.tar

# Apply secrets
kubectl apply -f k8s/secrets.yaml

# Deploy PostgreSQL (Bitnami chart)
helm install gamehost-postgres bitnami/postgresql \
  --set auth.username=gamehost,auth.password=gamehost,auth.database=gamehost

# Deploy app
kubectl apply -f k8s/deployment.yaml
kubectl apply -f k8s/service.yaml
kubectl apply -f k8s/ingress.yaml
kubectl apply -f k8s/pdb.yaml
```

The app is stateless; game state lives in PostgreSQL. Scale replicas freely.

### Health Checks

- `GET /live` — Container is running
- `GET /ready` — Database is connected
- `GET /health` — Overall health (DB + game count)

## Production Features

- **Structured JSON logging** with request IDs for traceability
- **Global error handling** with structured error responses
- **Security headers** (CSP, X-Frame-Options, HSTS, etc.)
- **CORS configuration**
- **Rate limiting** on auth and API endpoints
- **JWT admin sessions** with HttpOnly cookies
- **Database persistence** — game state survives restarts (PostgreSQL for prod)
- **Graceful shutdown** — SSE connections closed, DB pool disposed
- **Health check endpoints** for k8s liveness/readiness probes
- **PodDisruptionBudget** for k8s HA
- **Non-root container user**
- **Input validation** via Pydantic models on all endpoints

## Project Layout

```
game_host.py          # Entry point (uvicorn)
app/
  main.py             # FastAPI app + all API routes
  config.py           # Pydantic settings (env vars + validation)
  database.py         # SQLAlchemy async engine + session + health checks
  models.py           # SQLAlchemy DB models
  auth.py             # PIN hashing, JWT tokens, player session tokens
  logging_config.py   # Structured JSON logging
  middleware.py       # Request ID, security headers, logging
  events.py           # SSE + WebSocket broadcast hub
  manager.py          # Live game registry + DB persistence
  games/
    base.py           # Abstract game engine
    bingo.py          # Bingo engine (claim validation, rig modes)
    whackamole.py     # Whack-a-mole engine (60-min rounds, 3-point bonus)
    tictactoe.py      # Tic-tac-toe tournament (March Madness, rogue handling)
    registry.py       # Game type → engine class mapping
  static/
    css/style.css     # Simple classic white theme
    js/common.js      # Shared fetch/helpers
    js/tv.js          # TV page logic
    js/play.js        # Player join + all game UIs
    js/admin.js       # Admin page logic
  templates/
    play.html         # Player landing + game view
    tv.html           # TV display
    admin.html        # Admin control panel
    rules.html        # Game rules
k8s/                  # Kubernetes/k3s manifests
legacy-cpp/           # Original C++/Qt source (archived)
docker-compose.yml    # Local development with PostgreSQL
Dockerfile            # Multi-stage, non-root user
pyproject.toml        # Python package definition + dependencies
```

## Tech Stack

- **Python 3.11+**, FastAPI, Uvicorn
- **SQLAlchemy** (async) + PostgreSQL (prod) / SQLite (dev)
- **JWT** session tokens with HttpOnly cookies
- **SSE** for real-time TV updates
- **Vanilla HTML/CSS/JS** (no build step, no frontend framework)
- **Docker** + **Docker Compose** + **k3s** ready
- **Pydantic** for input validation
- **SlowAPI** for rate limiting

## Deploy on a Single Linux Server (Docker Compose)

This is the recommended deployment for a single server. No Kubernetes required.

### 1. Prepare the environment

```sh
# Clone the repo
git clone https://github.com/htharshtripathi2012-code/bingo.git
cd bingo

# Copy env template and set strong secrets
cp .env.example .env
nano .env   # set ADMIN_PIN, SECRET_KEY, POSTGRES_PASSWORD
```

### 2. Start the stack

```sh
docker compose up -d --build
```

### 3. Verify

```sh
# Check that both containers are running and healthy
docker compose ps

# Check health endpoint
curl http://localhost:33169/health
```

### 4. Manage

```sh
# View logs
docker compose logs -f

# View logs for one service
docker compose logs -f gamehost
docker compose logs -f db

# Restart the app
docker compose restart gamehost

# Rebuild and update (after pushing new code)
docker compose up -d --build

# Full shutdown (keeps data)
docker compose down

# Full shutdown and delete all data (PostgreSQL included)
docker compose down -v
```

### Access

| Service | URL |
|---------|-----|
| Play | `http://<server-ip>:33169/` |
| Admin | `http://<server-ip>:33169/admin` |
| TV | `http://<server-ip>:33169/tv` |
| Rules | `http://<server-ip>:33169/rules` |
| Health | `http://<server-ip>:33169/health` |

### Kubernetes / k3s

The `k8s/` directory still contains the original Kubernetes manifests (namespace, configmap, secret, PVCs, PostgreSQL, ingress, service, networkpolicy) and an Argo CD / k3s deploy script. Those are kept for reference if you later want to deploy to a cluster, but are not required for the Docker Compose single-server deployment.

## License

MIT (see LICENSE)
