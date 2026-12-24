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
}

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

function renderAdmin(state) {
  currentGameType = state.type;
  document.getElementById("admin-game-title").textContent = TYPE_NAMES[state.type] || state.type;

  for (const t of ["bingo", "tictactoe", "whackamole"]) {
    document.getElementById(`ctrl-${t}`).classList.toggle("hidden", state.type !== t);
    document.getElementById(`panel-${t}`).classList.toggle("hidden", state.type !== t);
  }

  const players = state.players || [];
  renderPlayers(players);

  if (state.type === "bingo") renderBingoAdmin(state, players);
  else if (state.type === "tictactoe") renderTicTacToeAdmin(state, players);
  else if (state.type === "whackamole") renderWhackamoleAdmin(state, players);

  // Set font slider value (avoid fighting the user while dragging)
  if (fontSlider && state.tv_font_size !== undefined && document.activeElement !== fontSlider) {
    fontSlider.value = state.tv_font_size;
  }
}

function renderPlayers(players) {
  const list = document.getElementById("players-list");
  if (!players.length) {
    list.innerHTML = '<span class="muted">No players yet.</span>';
    return;
  }
  list.innerHTML = "";
  for (const p of players) {
    const row = document.createElement("div");
    row.className = "list-row";
    row.innerHTML = `<span>${escapeHtml(p.nickname)}</span><span class="muted">${Number(p.score) || 0}</span>`;
    list.appendChild(row);
  }
}

function setStatusBadge(text, cls) {
  const el = document.getElementById("game-status-badge");
  el.textContent = text;
  el.className = "badge mb-1 " + cls;
}

// ---------- Bingo admin ----------
function renderBingoAdmin(state, players) {
  if (state.game_over) setStatusBadge("Game over", "badge-finished");
  else if (state.started) setStatusBadge("Active", "badge-active");
  else setStatusBadge("Lobby", "badge-lobby");

  document.getElementById("bingo-start").disabled = !!state.started;
  document.getElementById("bingo-draw").disabled = !state.started || !state.remaining || !state.remaining.length;

  document.getElementById("bingo-current").textContent = state.current || "—";
  document.getElementById("bingo-meta").textContent =
    `${state.remaining ? state.remaining.length : 0} remaining of ${state.total} · ` +
    `${state.confirmed_winners}/${state.num_prizes} winners`;

  const calledSet = new Set(state.called || []);
  const grid = document.getElementById("bingo-called");
  grid.innerHTML = "";
  for (let n = state.minimum || 1; n <= (state.maximum || 75); n++) {
    const cell = document.createElement("div");
    cell.className = "number" + (calledSet.has(n) ? " called" : "");
    cell.textContent = n;
    grid.appendChild(cell);
  }

  // Winning criteria
  const critEl = document.getElementById("bingo-criteria");
  const patterns = state.winning_patterns || [];
  if (patterns.length) {
    critEl.innerHTML = patterns.map(p => `<span class="badge mb-1">${escapeHtml(p.name)}</span>`).join("");
  } else {
    critEl.innerHTML = '<span class="muted">—</span>';
  }

  // Blocked patterns
  const blockedEl = document.getElementById("blocked-criteria");
  const blocked = state.blocked_patterns || [];
  const patternMap = {};
  patterns.forEach(p => { patternMap[p.key] = p.name; });
  if (blocked.length) {
    blockedEl.innerHTML = `<strong>Won patterns:</strong> ${blocked.map(b => escapeHtml(patternMap[b] || b)).join(", ")}`;
  } else {
    blockedEl.innerHTML = '<span class="muted">No patterns won yet.</span>';
  }

  // Winners
  const winEl = document.getElementById("bingo-winners");
  const winners = state.winners || [];
  if (!winners.length) {
    winEl.innerHTML = '<span class="muted">No winners yet.</span>';
  } else {
    winEl.innerHTML = winners.map(w => `<div class="list-row"><strong>${escapeHtml(w.nickname)}</strong><span class="muted">${escapeHtml(w.pattern_name || w.pattern)}</span></div>`).join("");
  }

  // Claims (only valid claims reach the backend; invalid ones are filtered out)
  const claimsEl = document.getElementById("claims-list");
  const claims = state.claims || [];
  if (!claims.length) {
    claimsEl.innerHTML = '<span class="muted">No valid claims yet.</span>';
    return;
  }
  claimsEl.innerHTML = "";
  for (const c of claims) {
    const item = document.createElement("div");
    item.className = "claim-item";

    const head = document.createElement("div");
    head.innerHTML = `<strong>${escapeHtml(c.nickname)}</strong>
      <span class="badge ${c.valid ? "badge-active" : "badge-finished"}">${c.valid ? "valid" : "invalid"}</span>` +
      (c.decision ? ` <span class="badge ${c.decision === "confirmed" ? "badge-active" : "badge-finished"}">${escapeHtml(c.decision)}</span>` : "");
    item.appendChild(head);

    const detail = document.createElement("div");
    detail.className = "small muted";
    detail.textContent = c.pattern_name ? `Pattern: ${escapeHtml(c.pattern_name)}` : "No pattern recorded.";
    item.appendChild(detail);

    const actions = document.createElement("div");
    actions.className = "claim-actions";
    if (!c.decision) {
      const confirmBtn = document.createElement("button");
      confirmBtn.className = "btn-primary btn-small";
      confirmBtn.textContent = "Confirm";
      confirmBtn.addEventListener("click", () => decideClaim(c.id, "confirmed"));
      actions.appendChild(confirmBtn);

      const declineBtn = document.createElement("button");
      declineBtn.className = "btn-small";
      declineBtn.textContent = "Decline";
      declineBtn.addEventListener("click", () => decideClaim(c.id, "declined"));
      actions.appendChild(declineBtn);
    } else if (c.decision === "confirmed") {
      const announced = state.winner_announcement && state.winner_announcement.claim_id === c.id;
      const btn = document.createElement("button");
      btn.className = "btn-small";
      btn.textContent = announced ? "Hide from TV" : "Announce on TV";
      btn.addEventListener("click", () => announceClaim(announced ? "" : c.id));
      actions.appendChild(btn);
    }
    item.appendChild(actions);
    claimsEl.appendChild(item);
  }
}

async function decideClaim(claimId, decision) {
  try {
    await json(`/api/bingo/${encodeURIComponent(currentGameId)}/claim-decision`, {
      method: "POST",
      body: { claim_id: claimId, decision },
    });
    refresh();
  } catch (err) {
    showAlert("error", err.message);
  }
}

async function announceClaim(claimId) {
  try {
    await json(`/api/bingo/${encodeURIComponent(currentGameId)}/announce`, {
      method: "POST",
      body: { claim_id: claimId, show: !!claimId },
    });
    refresh();
  } catch (err) {
    showAlert("error", err.message);
  }
}

// ---------- Tic-tac-toe admin ----------
function renderTicTacToeAdmin(state, players) {
  const started = state.bracket && state.bracket.length > 0;
  if (state.tournament_finished) setStatusBadge("Finished", "badge-finished");
  else if (started) setStatusBadge("Active", "badge-active");
  else setStatusBadge("Lobby", "badge-lobby");

  document.getElementById("ttt-start").disabled = started || state.tournament_finished;

  const nameOf = (id) => {
    const p = players.find((x) => x.id === id);
    return p ? p.nickname : "Player";
  };

  const container = document.getElementById("tictactoe-bracket");
  if (!started) {
    container.innerHTML = `<span class="muted">Tournament not started. ${players.length} player${players.length === 1 ? "" : "s"} joined (need at least 2).</span>`;
    return;
  }

  container.innerHTML = "";
  if (state.tournament_finished && state.champion_id) {
    const champion = document.createElement("div");
    champion.className = "alert success";
    champion.textContent = `Champion: ${nameOf(state.champion_id)}`;
    container.appendChild(champion);
  }

  state.bracket.forEach((round, idx) => {
    if (!round || !round.length) return;
    const roundEl = document.createElement("div");
    roundEl.className = "bracket-round";
    const title = document.createElement("h4");
    title.textContent = `Round ${idx + 1}`;
    roundEl.appendChild(title);
    const matchesEl = document.createElement("div");
    matchesEl.className = "bracket-matches";

    for (const entry of round) {
      const box = document.createElement("div");
      box.className = "bracket-match";
      if (entry.status === "bye" || !entry.player2_id) {
        box.innerHTML = `<strong>${escapeHtml(nameOf(entry.player1_id))}</strong><div class="small muted">Bye</div>`;
      } else {
        const m = entry.match_id ? (state.matches || {})[entry.match_id] : null;
        const status = m ? m.status : entry.status;
        let html = `<strong>${escapeHtml(nameOf(entry.player1_id))} vs ${escapeHtml(nameOf(entry.player2_id))}</strong>`;
        if (m) html += `<div class="small">${m.p1_wins} — ${m.p2_wins}</div>`;
        if (status === "finished" && m && m.winner_id) {
          html += `<div class="small muted">Winner: ${escapeHtml(nameOf(m.winner_id))}</div>`;
        } else if (status === "active") {
          html += `<div class="small muted">In progress</div>`;
        } else if (status === "pending") {
          html += `<div class="small muted">Upcoming</div>`;
        }
        box.innerHTML = html;
      }
      matchesEl.appendChild(box);
    }
    roundEl.appendChild(matchesEl);
    container.appendChild(roundEl);
  });
}

// ---------- Whack-a-mole admin ----------
function renderWhackamoleAdmin(state, players) {
  if (state.round_active) {
    const left = Math.max(0, state.time_remaining || 0);
    const mins = Math.floor(left / 60);
    const secs = left % 60;
    setStatusBadge(`Round active · ${mins}:${String(secs).padStart(2, "0")}`, "badge-active");
  } else {
    setStatusBadge("Round stopped", "badge-finished");
  }

  document.getElementById("wam-start").disabled = !!state.round_active;
  document.getElementById("wam-stop").disabled = !state.round_active;

  const list = document.getElementById("whackamole-scores");
  if (!players.length) {
    list.innerHTML = '<span class="muted">No scores yet.</span>';
    return;
  }
  list.innerHTML = "";
  for (const p of players) {
    const row = document.createElement("div");
    row.className = "list-row";
    row.innerHTML = `<span>${escapeHtml(p.nickname)}</span><span><strong>${Number(p.score) || 0}</strong> pts</span>`;
    list.appendChild(row);
  }
}

initAdmin();
