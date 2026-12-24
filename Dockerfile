FROM python:3.13-slim AS builder
WORKDIR /app
ENV PYTHONDONTWRITEBYTECODE=1 \
    PYTHONUNBUFFERED=1 \
    PIP_NO_CACHE_DIR=1 \
    PIP_DISABLE_PIP_VERSION_CHECK=1
RUN apt-get update && apt-get install -y --no-install-recommends gcc libpq-dev && rm -rf /var/lib/apt/lists/*
COPY pyproject.toml ./
# Install into system site-packages (not --user) so every user,
# including the non-root `gamehost` user, can import the packages.
RUN pip install .

FROM python:3.13-slim
WORKDIR /app
ENV PYTHONDONTWRITEBYTECODE=1 \
    PYTHONUNBUFFERED=1
RUN groupadd -r gamehost && useradd -r -g gamehost -d /app -s /sbin/nologin gamehost
# Copy installed packages and binaries from the builder's system environment
COPY --from=builder /usr/local/lib/python3.13/site-packages /usr/local/lib/python3.13/site-packages
COPY --from=builder /usr/local/bin /usr/local/bin
COPY --chown=gamehost:gamehost . .
USER gamehost
EXPOSE 33169
CMD ["python", "game_host.py"]
