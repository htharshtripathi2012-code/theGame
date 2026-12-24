/* TV page — public display */
let currentGameId = null;
let sse = null;
let reconnectTimer = null;
let tvTickTimer = null;
let wamEndAt = null;
let lastType = null;
let tvFontSize = 256;

const tvInfo = document.getElementById("tv-info");
const tvEmpty = document.getElementById("tv-empty");
const tvDisplay = document.getElementById("tv-display");
const tvCurrent = document.getElementById("tv-current");
const tvStatus = document.getElementById("tv-status");
const tvCalled = document.getElementById("tv-called");
const tvWinner = document.getElementById("tv-winner");
const tvWinnerName = document.getElementById("winner-name");
const tvWinnerPattern = document.getElementById("winner-pattern");
const tvRules = document.getElementById("tv-rules");
const rulesText = document.getElementById("rules-text");
const winnersList = document.getElementById("winners-list");

const TV_RULES_BASE = {
  bingo: (patterns) => {
    const names = patterns.map(p => p.name).join(", ");
    return `Winning patterns for this game: ${names}. Numbers are drawn one at a time from 1 to 75 (the center cell is free). Mark called numbers on your card. When you complete a winning pattern, press "Claim Bingo". The admin confirms or rejects your claim. Each pattern can only be won once per game; a pattern already won is blocked for everyone else until a New Game. A player who already won can only win again on Full House, and only one player can win Full House. The game ends when all prizes are claimed.`;
  },
  tictactoe: "Single-elimination bracket. Each match is first to 3 wins. Rounds advance automatically. A player who does not move within 60 seconds forfeits.",
  whackamole: "12x12 grid. Click moles as fast as you can. Each whack is 1 point; the first player to hit a mole gets 3 points. Round lasts 60 minutes.",
};

function applyFontSize(size) {
  tvFontSize = Math.max(64, Math.min(512, Number(size) || 256));
  const root = document.documentElement.style;
  root.setProperty("--tv-font-size", tvFontSize + "px");
  const scaled = (factor, lo, hi) =>
    Math.round(Math.max(lo, Math.min(hi, tvFontSize * factor))) + "px";
  root.setProperty("--tv-current", scaled(0.8, 48, 240));
  root.setProperty("--tv-status", scaled(0.16, 18, 48));
  root.setProperty("--tv-called", scaled(0.11, 14, 30));
  root.setProperty("--tv-winner-h2", scaled(0.15, 18, 44));
  root.setProperty("--tv-winner-name", scaled(0.5, 32, 140));
  root.setProperty("--tv-winner-pattern", scaled(0.18, 18, 52));
  root.setProperty("--tv-rules-h3", scaled(0.14, 18, 38));
  root.setProperty("--tv-rules-p", scaled(0.11, 16, 30));
  root.setProperty("--tv-winner-row", scaled(0.14, 18, 38));
  root.setProperty("--tv-top", scaled(0.08, 16, 28));
}

document.getElementById("tv-watch-form").addEventListener("submit", (e) => {
  e.preventDefault();
  const id = document.getElementById("tv-game-id").value.trim();
  if (!id) return;
  window.history.replaceState(null, "", `/tv?game=${encodeURIComponent(id)}`);
  watch(id);
});

async function watch(gameId) {
  currentGameId = gameId;
  tvInfo.textContent = `Game Pin: ${gameId}`;
  document.getElementById("tv-game-id").value = gameId;

  if (sse) sse.close();
  if (reconnectTimer) clearTimeout(reconnectTimer);
  if (tvTickTimer) clearInterval(tvTickTimer);
  wamEndAt = null;

  try {
    const st = await json(`/api/admin/public/${encodeURIComponent(gameId)}`);
    renderTV(st);
  } catch (err) {
    tvDisplay.classList.add("hidden");
    tvEmpty.classList.remove("hidden");
    tvEmpty.textContent = "Game not found.";
    return;
  }

  connectSSE();
  if (!tvTickTimer) tvTickTimer = setInterval(tvTick, 500);
}

function connectSSE() {
  if (sse) sse.close();
  sse = new EventSource(`/api/stream/${encodeURIComponent(currentGameId)}`);
  sse.addEventListener("state", (e) => {
    try { renderTV(JSON.parse(e.data)); } catch (err) { console.error(err); }
  });
  sse.onerror = () => {
    if (sse) sse.close();
    reconnectTimer = setTimeout(connectSSE, 3000);
  };
}

(function initTV() {
  const gameParam = new URLSearchParams(window.location.search).get("game");
  if (gameParam) watch(gameParam);
})();

function renderTV(st) {
  if (!st) return;
  lastType = st.type;

  // Apply font size from state
  if (st.tv_font_size) {
    applyFontSize(st.tv_font_size);
  }

  tvEmpty.classList.add("hidden");
  tvDisplay.classList.remove("hidden");

  // Rules banner
  if (st.rules_showing) {
    if (st.type === "bingo" && st.winning_patterns) {
      rulesText.textContent = TV_RULES_BASE.bingo(st.winning_patterns);
    } else {
      rulesText.textContent = TV_RULES_BASE[st.type] || "";
    }
    tvRules.classList.add("show");
  } else {
    tvRules.classList.remove("show");
  }

  // Winner banner (latest winner only)
  if (st.winner_announcement) {
    tvWinnerName.textContent = st.winner_announcement.nickname;
    const pat = st.winner_announcement.pattern_name ? st.winner_announcement.pattern_name : "";
    tvWinnerPattern.textContent = pat;
    tvWinner.classList.add("show");
  } else {
    tvWinner.classList.remove("show");
  }

  // Winners list
  renderWinners(st.winners || []);

  if (st.type === "bingo") renderBingo(st);
  else if (st.type === "tictactoe") renderTicTacToe(st);
  else if (st.type === "whackamole") renderWhackamole(st);
}

function renderWinners(winners) {
  if (!winners.length) {
    winnersList.innerHTML = '<span class="muted small">No winners yet.</span>';
    return;
  }
  winnersList.innerHTML = winners.map((w) =>
    `<div class="winner-row">` +
      `<span class="winner-name">${escapeHtml(w.nickname)}</span>` +
      `<span class="winner-sep">—</span>` +
      `<span class="winner-pattern">${escapeHtml(w.pattern_name || w.pattern)}</span>` +
    `</div>`
  ).join("");
}

function setCalled(labels) {
  tvCalled.innerHTML = "";
  for (const label of labels || []) {
    const div = document.createElement("div");
    div.className = "number called";
    div.textContent = label;
    tvCalled.appendChild(div);
  }
}

function renderBingo(st) {
  // Player should NOT see the current number on TV? No - TV shows it. Player doesn't.
  tvCurrent.textContent = st.current || "—";
  if (!st.started) {
    tvStatus.textContent = "Waiting for admin to start";
  } else if (st.game_over) {
    tvStatus.textContent = `Game over · ${st.confirmed_winners} winner${st.confirmed_winners === 1 ? "" : "s"}`;
  } else {
    tvStatus.textContent = `${st.called_labels ? st.called_labels.length : 0} called · ${st.remaining} remaining · ${st.confirmed_winners}/${st.num_prizes ?? st.winner_limit} winners`;
  }
  setCalled(st.called_labels || []);
}

function renderTicTacToe(st) {
  const players = st.players || [];
  const nameOf = (id) => {
    const p = players.find((x) => x.id === id);
    return p ? p.nickname : "Player";
  };
  const started = Object.keys(st.matches || {}).length > 0;
  if (st.tournament_finished && st.champion_id) {
    tvCurrent.textContent = nameOf(st.champion_id);
    tvStatus.textContent = "Tournament champion";
  } else if (started) {
    tvCurrent.textContent = `Round ${st.current_round}`;
    tvStatus.textContent = "Tournament in progress";
  } else {
    tvCurrent.textContent = "—";
    tvStatus.textContent = "Waiting for admin to start";
  }
  setCalled([]);
}

function renderWhackamole(st) {
  setCalled([]);
  if (st.round_active) {
    wamEndAt = Date.now() + (st.time_remaining || 0) * 1000;
    tvCurrent.textContent = "Whack!";
    tvTick();
  } else {
    wamEndAt = null;
    if (st.winner && st.winner.score > 0) {
      tvCurrent.textContent = st.winner.nickname;
      tvStatus.textContent = `Round over · ${st.winner.score} pts`;
    } else {
      tvCurrent.textContent = "—";
      tvStatus.textContent = "Waiting for admin to start round";
    }
  }
}

function tvTick() {
  if (lastType !== "whackamole" || !wamEndAt) return;
  const left = Math.max(0, Math.floor((wamEndAt - Date.now()) / 1000));
  const mins = Math.floor(left / 60);
  const secs = left % 60;
  tvStatus.textContent = `Time left: ${mins}:${String(secs).padStart(2, "0")}`;
}
