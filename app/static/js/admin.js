/* Admin page — login, game list, per-game controls */
let currentGameId = null;
let currentGameType = null;
let currentGamePin = null;
let pollTimer = null;
let fontSlider = null;
let fontSliderTimeout = null;

const loginView = document.getElementById("login-view");
const appView = document.getElementById("app-view");
const lobbyView = document.getElementById("lobby-view");
const gameAdminView = document.getElementById("game-admin-view");
const gamesList = document.getElementById("games-list");
const numPrizesWrap = document.getElementById("num-prizes-wrap");
const newGameType = document.getElementById("new-game-type");

// ---------- Auth ----------
async function initAdmin() {
  try {
    await json("/api/games");
    showApp();
    const gameParam = new URLSearchParams(window.location.search).get("game");
    if (gameParam) {
      openGame(gameParam);
    } else {
      showLobby();
      loadGames();
    }
  } catch (err) {
    showLogin();
  }
}

function showLogin() {
  if (pollTimer) { clearInterval(pollTimer); pollTimer = null; }
  appView.classList.add("hidden");
  loginView.classList.remove("hidden");
}

function showApp() {
  loginView.classList.add("hidden");
  appView.classList.remove("hidden");
}

document.getElementById("login-form").addEventListener("submit", async (e) => {
  e.preventDefault();
  clearAlert();
  const pin = document.getElementById("pin-input").value;
  const btn = e.target.querySelector("button");
  setButtonLoading(btn, true);
  try {
    await json("/api/auth/admin-login", { method: "POST", body: { pin } });
    document.getElementById("pin-input").value = "";
    showApp();
    showLobby();
    loadGames();
  } catch (err) {
    showAlert("error", "Invalid PIN");
  } finally {
    setButtonLoading(btn, false);
  }
});

document.getElementById("logout-btn").addEventListener("click", async () => {
  try { await json("/api/auth/admin-logout", { method: "POST" }); } catch (err) {}
  window.location.href = "/admin";
});

// Show/hide num_prizes field based on game type
newGameType.addEventListener("change", () => {
  numPrizesWrap.style.display = newGameType.value === "bingo" ? "block" : "none";
});
numPrizesWrap.style.display = newGameType.value === "bingo" ? "block" : "none";

// ---------- Lobby ----------
function showLobby() {
  if (pollTimer) { clearInterval(pollTimer); pollTimer = null; }
  currentGameId = null;
  currentGameType = null;
  currentGamePin = null;
  gameAdminView.classList.add("hidden");
  lobbyView.classList.remove("hidden");
  if (window.location.search) {
    window.history.replaceState(null, "", "/admin");
  }
}

function statusBadgeClass(status) {
  if (status === "active") return "badge-active";
  if (status === "lobby") return "badge-lobby";
  return "badge-finished";
}

async function loadGames() {
  try {
    const data = await json("/api/games");
    gamesList.innerHTML = "";
    if (!data.games || !data.games.length) {
      gamesList.innerHTML = '<span class="muted">No games yet. Create one above.</span>';
      return;
    }
    for (const g of data.games) {
      const row = document.createElement("div");
      row.className = "list-row";

      const left = document.createElement("div");
      left.innerHTML = `<strong>${escapeHtml(TYPE_NAMES[g.type] || g.type)}</strong>
        <span class="badge ${statusBadgeClass(g.status)}">${escapeHtml(g.status)}</span>
        <div class="small muted">Pin: <code>${escapeHtml(g.pin || g.id)}</code></div>`;
      row.appendChild(left);

      const actions = document.createElement("div");
      actions.className = "actions";
      const openBtn = document.createElement("button");
      openBtn.className = "btn-primary btn-small";
      openBtn.textContent = "Open";
      openBtn.addEventListener("click", () => openGame(g.id, g.type, g.pin));
      actions.appendChild(openBtn);
      const tvLink = document.createElement("a");
      tvLink.className = "btn btn-small";
      tvLink.href = `/tv?game=${encodeURIComponent(g.pin || g.id)}`;
      tvLink.target = "_blank";
      tvLink.textContent = "TV";
      actions.appendChild(tvLink);
      row.appendChild(actions);

      gamesList.appendChild(row);
    }
  } catch (err) {
    if (err.status === 401) showLogin();
    else gamesList.innerHTML = `<span class="muted">Could not load games: ${escapeHtml(err.message)}</span>`;
  }
}

document.getElementById("create-game-form").addEventListener("submit", async (e) => {
  e.preventDefault();
  clearAlert();
  const type = document.getElementById("new-game-type").value;
  const config = {};
  if (type === "bingo") {
    const np = parseInt(document.getElementById("new-game-prizes").value, 10);
    if (!np || np < 1 || np > 27) {
      showAlert("error", "Number of prizes must be between 1 and 27.");
      return;
    }
    config.num_prizes = np;
  }
  const btn = e.target.querySelector("button");
  setButtonLoading(btn, true);
  try {
    const res = await json("/api/games", {
      method: "POST",
      body: { type, admin_pin: "admin", config },
    });
    showAlert("success", `Game created. Share Pin: ${res.pin}`);
    await loadGames();
    openGame(res.id, type, res.pin);
    if (type === "bingo") {
      try {
        const st = await json(`/api/admin/state/${encodeURIComponent(res.pin)}`);
        showCriteriaPopup(st);
      } catch (err) {}
    }
  } catch (err) {
    showAlert("error", "Create failed: " + err.message);
  } finally {
    setButtonLoading(btn, false);
  }
});

// ---------- Per-game view ----------
function openGame(gameId, type, pin) {
  // All game API routes address games by their 3-digit pin.
  currentGameId = pin || gameId;
  currentGameType = type;
  currentGamePin = pin || gameId;
  lobbyView.classList.add("hidden");
  gameAdminView.classList.remove("hidden");

  document.getElementById("admin-game-title").textContent = type ? (TYPE_NAMES[type] || type) : "Game";
  document.getElementById("admin-game-pin").textContent = currentGamePin || "—";
  document.getElementById("tv-link").href = `/tv?game=${encodeURIComponent(currentGameId)}`;
  document.querySelectorAll("#game-admin-view .controls, #game-admin-view [id^='panel-']").forEach((el) => el.classList.add("hidden"));

  if (pollTimer) clearInterval(pollTimer);
  refresh();
  pollTimer = setInterval(refresh, 2000);
});

document.getElementById("back-to-lobby").addEventListener("click", () => {
  showLobby();
  loadGames();
});

async function refresh() {
  if (!currentGameId) return;
  try {
    const state = await json(`/api/admin/state/${encodeURIComponent(currentGameId)}`);
    renderAdmin(state);
  } catch (err) {
    if (err.status === 401) {
      showLogin();
    } else if (err.status === 404) {
      showAlert("error", "Game not found.");
      showLobby();
      loadGames();
    }
  }
}

function action(path) {
  return json(path, { method: "POST" }).then(() => {
    refresh();
    return loadGames();
  }).catch((err) => {
    showAlert("error", err.message);
  });
}

document.getElementById("bingo-start").addEventListener("click", () => {
  action(`/api/bingo/${encodeURIComponent(currentGameId)}/start`);
});
document.getElementById("bingo-draw").addEventListener("click", () => {
  action(`/api/bingo/${encodeURIComponent(currentGameId)}/draw`);
});
document.getElementById("bingo-new").addEventListener("click", () => {
  if (!confirm("Start a new bingo round? Called numbers, claims, and winners will be cleared.")) return;
  action(`/api/bingo/${encodeURIComponent(currentGameId)}/new-game`);
});
document.getElementById("bingo-show-rules").addEventListener("click", () => {
  action(`/api/bingo/${encodeURIComponent(currentGameId)}/show-rules`);
});
document.getElementById("bingo-hide-rules").addEventListener("click", () => {
  action(`/api/bingo/${encodeURIComponent(currentGameId)}/hide-rules`);
});
document.getElementById("bingo-show-criteria").addEventListener("click", () => {
  if (!currentGameId) return;
  json(`/api/bingo/${encodeURIComponent(currentGameId)}/show-rules`, {
    method: "POST",
  }).then(() => showCriteriaPopup()).catch((err) => showAlert("error", err.message));
});

function showCriteriaPopup(state) {
  const patterns = state ? state.winning_patterns : [];
  const list = patterns.map(p => `• ${p.name}`).join("\n");
  const prizeLabel = state ? (state.num_prizes === 1 ? "1 prize" : `${state.num_prizes} prizes`) : "unknown";
  showPopup("Winning Criteria", `This game has ${prizeLabel}.\n\nWinning patterns:\n${list}\n\nEach pattern can only be won once per game. The Full House can only be won by one player. A player who already won can only win again on Full House.`);
}
document.getElementById("bingo-hide-criteria").addEventListener("click", () => {
  if (!currentGameId) return;
  json(`/api/bingo/${encodeURIComponent(currentGameId)}/hide-rules`, {
    method: "POST",
  }).then(() => {
    const tvRules = document.getElementById("tv-rules");
    if (tvRules) tvRules.classList.remove("show");
  }).catch((err) => showAlert("error", err.message));
});
document.getElementById("ttt-start").addEventListener("click", () => {
  action(`/api/tictactoe/${encodeURIComponent(currentGameId)}/start`);
});
document.getElementById("ttt-reset").addEventListener("click", () => {
  if (!confirm("Reset the tournament? All match progress will be lost.")) return;
  action(`/api/tictactoe/${encodeURIComponent(currentGameId)}/reset`);
});
document.getElementById("wam-start").addEventListener("click", () => {
  action(`/api/whackamole/${encodeURIComponent(currentGameId)}/start-round`);
});
document.getElementById("wam-stop").addEventListener("click", () => {
  action(`/api/whackamole/${encodeURIComponent(currentGameId)}/stop-round`);
});

// TV font size control (debounced)
fontSlider = document.getElementById("bingo-tv-font");
if (fontSlider) {
  fontSlider.addEventListener("input", (e) => {
    const size = parseInt(e.target.value, 10);
    if (fontSliderTimeout) clearTimeout(fontSliderTimeout);
    fontSliderTimeout = setTimeout(async () => {
      if (!currentGameId) return;
      try {
        await json(`/api/bingo/${encodeURIComponent(currentGameId)}/tv-font`, {
          method: "POST",
          body: { font_size: size },
        });
      } catch (err) {
        showAlert("error", "Could not update TV font size: " + err.message);
      }
    }, 200);
  });
}

// ---------- New: Number lookup, end game, force add, kick ----------
document.getElementById("bingo-numbers-called").addEventListener("click", () => {
  if (!currentGameId) return;
  json(`/api/bingo/${encodeURIComponent(currentGameId)}/called-numbers`, {
    method: "GET",
  }).then((data) => {
    const called = data.called || [];
    const labels = called.map(n => String(n));
    showPopup("Called Numbers", `Numbers called: ${labels.join(", ") || "None yet"}\nTotal: ${called.length}`);
  }).catch((err) => showAlert("error", err.message));
});

document.getElementById("bingo-end-game").addEventListener("click", () => {
  if (!currentGameId) return;
  if (!confirm("End current game? This will reset all numbers, claims, and winners.")) return;
  json(`/api/bingo/${encodeURIComponent(currentGameId)}/end`, {
    method: "POST",
  }).then(() => {
    showAlert("success", "Game has been ended.");
    // Refresh to update UI
    refresh();
    // Go back to lobby after a moment
    setTimeout(() => {
      showLobby();
      loadGames();
    }, 1500);
  }).catch((err) => showAlert("error", err.message));
});

// Force add player
async function forceAddPlayer() {
  if (!currentGameId) return;
  const nickname = prompt("Enter nickname for the new player:", "");
  if (!nickname) return;
  try {
    await json(`/api/bingo/${encodeURIComponent(currentGameId)}/force-add`, {
      method: "POST",
      body: { nickname },
    });
    showAlert("success", `Player "${nickname}" added.`);
    refresh();
  } catch (err) {
    showAlert("error", err.message);
  }
}

// Kick player
async function kickPlayer() {
  if (!currentGameId) return;
  const state = await json(`/api/admin/state/${encodeURIComponent(currentGameId)}`);
  const players = state.players || [];
  if (!players.length) {
    showAlert("error", "No players in the game.");
    return;
  }
  // Show player selection
  const playerOptions = players.map(p => `${p.nickname} (${p.id.slice(0, 8)}...)`).join("\n");
  const selected = prompt(`Select player to kick:\n${playerOptions}\n\nEnter nickname:`);
  if (!selected) return;
  const player = players.find(p => p.nickname === selected);
  if (!player) {
    showAlert("error", "Player not found.");
    return;
  }
  if (!confirm(`Are you sure you want to kick "${player.nickname}"?`)) return;
  try {
    await json(`/api/bingo/${encodeURIComponent(currentGameId)}/kick`, {
      method: "POST",
      body: { player_id: player.id },
    });
    showAlert("success", `Player "${player.nickname}" has been kicked.`);
    refresh();
  } catch (err) {
    showAlert("error", err.message);
  }
}

// Add event listeners after the page loads
document.addEventListener("DOMContentLoaded", () => {
  document.getElementById("bingo-force-add") = document.getElementById("bingo-force-add") || document.createElement("button");
  // The buttons are injected via HTML; event listeners will be attached by initAdmin
});

// Escape HTML function
function escapeHtml(text) {
  if (typeof text === "undefined" || text === null) return "";
  return text.replace(/&/g, "&amp;").replace(/</g, "&lt;").replace(/>/g, "&gt;").replace(/"/g, "&quot;");
}