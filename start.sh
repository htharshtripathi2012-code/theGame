#!/usr/bin/env bash
set -euo pipefail

cd "$(dirname "$0")"

if [ ! -d ".venv" ]; then
  echo "Creating venv..."
  python3 -m venv .venv
fi

source .venv/bin/activate

if [ ! -f ".env" ]; then
  echo "Creating .env from template..."
  cp .env.example .env 2>/dev/null || true
fi

pip install -e . -q

echo "Starting Game Host on http://localhost:33169"
python game_host.py
