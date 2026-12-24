/* Play page — join + player view for all games */
let gid = null;
let gtype = null;
let me = null;
let sse = null;
let reconnectTimer = null;
let moleTimer = null;

const joinView = document.getElementById("join-view");
const joinForm = document.getElementById("join-form");
const gameView = document.getElementById("game-view");
const gameTitle = document.getElementById("game-title");
const playerInfo = document.getElementById("player-info");
const gameContent = document.getElementById("game-content");
const alertBox = document.getElementById("alert-container");

// ---------- Join ----------
joinForm.addEventListener("submit", async (e) => {
  e.preventDefault();
  clearAlert();
  const gamePin = document.getElementById("game-id").value.trim();
  const nickname = document.getElementById("nickname").value.trim() || "Player";
  if (!gamePin) return;

  const btn = joinForm.querySelector("button");
  setButtonLoading(btn, true);
  try {
    const st = await json(`/api/admin/public/${encodeURIComponent(gamePin)}`);
    const player = await json(`/api/${st.type}/${encodeURIComponent(gamePin)}/join`, {
      method: "POST",
      body: { nickname },
    });
    gid = gamePin;
    gtype = st.type;
    me = player;

    joinView.classList.add("hidden");
    gameView.classList.remove("hidden");
    gameTitle.textContent = TYPE_NAMES[gtype] || gtype;
    playerInfo.textContent = `Playing as ${player.nickname}`;

    setupGameUI();
    connectSSE();
    refreshState();
  } catch (err) {
    showAlert("error", "Could not join game: " + err.message);
  } finally {
    setButtonLoading(btn, false);
  }
});

document.getElementById("leave-btn").addEventListener("click", () => {
  if (sse) sse.close();
  if (reconnectTimer) clearTimeout(reconnectTimer);
  if (moleTimer) clearInterval(moleTimer);
  window.location.reload();
});

// Pre-fill game pin from ?game=
(function initFromUrl() {
  const gameParam = new URLSearchParams(window.location.search).get("game");
  if (gameParam) document.getElementById("game-id").value = gameParam;
})();

// ---------- SSE ----------
function connectSSE() {
  if (sse) sse.close();
  sse = new EventSource(`/api/stream/${encodeURIComponent(gid)}`);

  sse.addEventListener("state", (e) => {
    try { renderState(JSON.parse(e.data)); } catch (err) { console.error(err); }
  });

  // Player-specific claim rejection notification
  sse.addEventListener("claim_rejected", (e) => {
    try {
      const d = JSON.parse(e.data);
      if (d.player_id === me.id) {
        showPopup("Claim Rejected", d.message || "Your claim was rejected because it did not match a valid winning pattern.");
      }
    } catch (err) {}
  });

  if (gtype === "whackamole") {
    sse.addEventListener("mole-spawn", (e) => {
      try { highlightMole(JSON.parse(e.data).hole); } catch (err) {}
    });
    sse.addEventListener("mole-despawn", (e) => {
      try { clearMole(JSON.parse(e.data).hole); } catch (err) {}
    });
    sse.addEventListener("whack-result", (e) => {
      try {
        const d = JSON.parse(e.data);
        clearMole(d.hole);
        if (d.player_id === me.id) setScore(d.new_score);
      } catch (err) {}
    });
  }

  sse.onerror = () => {
    if (sse) sse.close();
    reconnectTimer = setTimeout(connectSSE, 3000);
  };
}

async function refreshState() {
  try {
    const st = await json(`/api/admin/public/${encodeURIComponent(gid)}`);
    renderState(st);
  } catch (err) {
    console.error(err);
  }
}

function renderState(st) {
  if (!st) return;
  if (st.type === "bingo") renderBingoState(st);
  else if (st.type === "tictactoe") renderTicTacToeState(st);
  else if (st.type === "whackamole") renderWhackamoleState(st);
}

// ---------- Setup game UI ----------
function setupGameUI() {
  if (gtype === "bingo") {
    gameContent.innerHTML = `
      <div id="bingo-win" class="alert success hidden"></div>
      <div class="card">
        <div class="flex mb-1">
          <h3>Your Card</h3>
          <span id="bingo-status" class="small muted">Waiting for game to start&hellip;</span>
        </div>
        <div id="bingo-card" class="bingo-card-grid"></div>
        <p class="small muted center">Numbers are called on the TV. Click a number on your card when it is called. Center cell is free.</p>
      </div>
      <div class="card">
        <button id="bingo-claim" class="btn-primary btn-block" type="button">Claim Bingo</button>
        <p id="bingo-claim-note" class="small muted center"></p>
      </div>
    `;
    bingoInit();
  } else if (gtype === "tictactoe") {
    gameContent.innerHTML = `
      <div id="ttt-win" class="alert success hidden"></div>
      <div class="card">
        <div class="flex mb-1">
          <h3>Your Match</h3>
          <span id="ttt-status" class="small muted">Loading&hellip;</span>
        </div>
        <div id="ttt-score" class="small center muted"></div>
        <div id="ttt-board" class="ttt-board"></div>
      </div>
      <div class="card">
        <h3>Bracket</h3>
        <div id="ttt-bracket" class="small muted">Tournament not started.</div>
      </div>
    `;
    tttInit();
  } else if (gtype === "whackamole") {
    gameContent.innerHTML = `
      <div class="card">
        <div class="flex mb-1">
          <h3>Whack-a-Mole</h3>
          <div class="small"><strong>Score:</strong> <span id="wam-score">0</span></div>
        </div>
        <div class="flex mb-1">
          <span id="wam-status" class="small muted">Waiting for round to start&hellip;</span>
          <span id="wam-timer" class="small muted">--:--</span>
        </div>
        <div id="wam-grid" class="mole-grid"></div>
      </div>
    `;
    wamInit();
  }
}

// ---------- BINGO ----------
let bingoStarted = false;
let bingoMarks = new Set();
let bingoCard = [];
let bingoLastCurrent = null;
let bingoClaimLocked = false;

function bingoInit() {
  bingoCard = me.card || [];
  bingoMarks = new Set(me.marks || []);
  bingoClaimLocked = false;

  const grid = document.getElementById("bingo-card");
  grid.innerHTML = "";
  for (let i = 0; i < 25; i++) {
    const num = bingoCard[i];
    const cell = document.createElement("div");
    cell.className = "bingo-cell";
    if (num === 0) {
      cell.classList.add("free");
      cell.textContent = "FREE";
    } else {
      cell.textContent = num;
      if (bingoMarks.has(num)) cell.classList.add("marked");
      cell.addEventListener("click", () => bingoMark(num, cell));
    }
    grid.appendChild(cell);
  }

  document.getElementById("bingo-claim").addEventListener("click", bingoClaim);
}

function bingoMark(num, cell) {
  if (bingoMarks.has(num)) return;
  if (!bingoStarted) {
    showAlert("info", "Wait for the admin to start the game.");
    return;
  }
  json(`/api/bingo/${encodeURIComponent(gid)}/mark`, {
    method: "POST",
    body: { marks: [num] },
  }).then((res) => {
    bingoMarks = new Set(res.marks || [...bingoMarks, num]);
    cell.classList.add("marked");
  }).catch((err) => {
    // Silently ignore mark errors - numbers on the card can be marked
    // regardless of whether they've been called yet; validation happens at claim time
    bingoMarks.add(num);
    cell.classList.add("marked");
  });
}

async function bingoClaim() {
  if (!bingoStarted) {
    showAlert("info", "Wait for the admin to start the game.");
    return;
  }
  try {
    const res = await json(`/api/bingo/${encodeURIComponent(gid)}/claim`, {
      method: "POST",
      body: { marks: Array.from(bingoMarks) },
    });
    if (res.valid) {
      showAlert("success", res.message || "Claim sent to the admin.");
    } else {
      // Rejected — backend also sends a claim_rejected SSE; showPopup replaces duplicates.
      showPopup("Claim Rejected", res.message || res.error || "Claim rejected.");
    }
    bingoClaimLocked = true;
    const btn = document.getElementById("bingo-claim");
    const note = document.getElementById("bingo-claim-note");
    if (btn) btn.disabled = true;
    if (note) note.textContent = "Claim sent. Wait for the next number to claim again.";
  } catch (err) {
    if (err.message.toLowerCase().includes("already submitted") || err.message.toLowerCase().includes("already claimed")) {
      bingoClaimLocked = true;
      const btn = document.getElementById("bingo-claim");
      if (btn) btn.disabled = true;
      const note = document.getElementById("bingo-claim-note");
      if (note) note.textContent = "You already claimed for this number. Wait for the next draw.";
      showPopup("Claim Rejected", err.message);
    } else {
      showPopup("Claim Rejected", err.message);
    }
  }
}

function renderBingoState(st) {
  bingoStarted = !!st.started;
  const status = document.getElementById("bingo-status");
  const win = document.getElementById("bingo-win");
  if (!status) return;

  const calledCount = st.total - st.remaining;
  if (!st.started) {
    status.textContent = "Waiting for admin to start";
  } else if (st.game_over) {
    status.textContent = `Game over · ${st.confirmed_winners} winner${st.confirmed_winners === 1 ? "" : "s"}`;
  } else {
    status.textContent = `${calledCount} called · ${st.confirmed_winners}/${st.num_prizes ?? st.winner_limit} winners`;
  }

  if (st.winner_announcement) {
    const pat = st.winner_announcement.pattern_name ? ` (${st.winner_announcement.pattern_name})` : "";
    win.textContent = `${st.winner_announcement.nickname} wins!${pat}`;
    win.classList.remove("hidden");
  } else {
    win.classList.add("hidden");
  }

  // A new game was started — clear all marks on the card.
  if (bingoLastCurrent !== null && st.current === null) {
    bingoMarks.clear();
    document.querySelectorAll("#bingo-card .bingo-cell").forEach((cell, idx) => {
      if (bingoCard[idx] !== 0) cell.classList.remove("marked");
    });
  }

  // A new number was drawn — allow a new claim if the previous one was already submitted.
  if (st.current !== bingoLastCurrent) {
    bingoLastCurrent = st.current;
    if (bingoClaimLocked) {
      bingoClaimLocked = false;
      const btn = document.getElementById("bingo-claim");
      const note = document.getElementById("bingo-claim-note");
      if (btn) btn.disabled = false;
      if (note) note.textContent = "";
    }
  }

  const btn = document.getElementById("bingo-claim");
  if (btn) btn.disabled = bingoClaimLocked || !st.started || st.game_over;
}

// ---------- TIC-TAC-TOE ----------
let tttActiveMatch = null;
let tttMyPiece = null;
let tttBoardCells = [];

function tttInit() {
  const board = document.getElementById("ttt-board");
  board.innerHTML = "";
  tttBoardCells = [];
  for (let i = 0; i < 9; i++) {
    const cell = document.createElement("div");
    cell.className = "ttt-cell";
    cell.addEventListener("click", () => tttMove(i));
    board.appendChild(cell);
    tttBoardCells.push(cell);
  }
}

function tttMove(position) {
  if (!tttActiveMatch) return;
  if (tttActiveMatch.current_turn !== me.id) return;
  if (tttActiveMatch.current_board && tttActiveMatch.current_board[Math.floor(position / 3)][position % 3]) return;

  json(`/api/tictactoe/${encodeURIComponent(gid)}/move`, {
    method: "POST",
    body: { match_id: tttActiveMatch.match_id, position },
  }).catch((err) => showAlert("error", err.message));
}

function renderTicTacToeState(st) {
  const players = st.players || [];
  const nameOf = (id) => {
    const p = players.find((x) => x.id === id);
    return p ? p.nickname : "Player";
  };

  let match = null;
  for (const m of Object.values(st.matches || {})) {
    if ((m.player1_id === me.id || m.player2_id === me.id) && m.status === "active") {
      match = m;
      break;
    }
  }
  tttActiveMatch = match;

  const statusEl = document.getElementById("ttt-status");
  const scoreEl = document.getElementById("ttt-score");
  const winEl = document.getElementById("ttt-win");

  if (match) {
    tttMyPiece = match.player1_id === me.id ? "X" : "O";
    const opponentId = match.player1_id === me.id ? match.player2_id : match.player1_id;
    const myTurn = match.current_turn === me.id;
    statusEl.textContent = myTurn ? `Your turn (${tttMyPiece})` : `Waiting for ${nameOf(opponentId)}`;
    scoreEl.textContent = `${nameOf(match.player1_id)} ${match.p1_wins} — ${match.p2_wins} ${nameOf(match.player2_id)} · First to ${st.wins_needed} wins`;
    const b = match.current_board || [[null, null, null], [null, null, null], [null, null, null]];
    for (let r = 0; r < 3; r++) {
      for (let c = 0; c < 3; c++) {
        const cell = tttBoardCells[r * 3 + c];
        const val = b[r][c];
        cell.textContent = val || "";
        cell.className = "ttt-cell" + (val ? " taken" : "") + (val === "X" ? " x" : val === "O" ? " o" : "");
      }
    }
  } else {
    for (const cell of tttBoardCells) {
      cell.textContent = "";
      cell.className = "ttt-cell";
    }
    scoreEl.textContent = "";
    if (st.tournament_finished && st.champion_id) {
      statusEl.textContent = st.champion_id === me.id ? "You are the champion!" : `Champion: ${nameOf(st.champion_id)}`;
    } else if (!Object.keys(st.matches || {}).length) {
      statusEl.textContent = "Waiting for the admin to start the tournament";
    } else {
      statusEl.textContent = "Waiting for your next match…";
    }
  }

  if (st.tournament_finished && st.champion_id === me.id) {
    winEl.textContent = "You won the tournament!";
    winEl.classList.remove("hidden");
  } else {
    winEl.classList.add("hidden");
  }

  renderBracket(document.getElementById("ttt-bracket"), st, nameOf);
}

function renderBracket(container, st, nameOf) {
  const bracket = st.bracket || [];
  if (!bracket.length) {
    container.innerHTML = '<span class="muted">Tournament not started.</span>';
    return;
  }
  container.innerHTML = "";
  bracket.forEach((round, idx) => {
    if (!round || !round.length) return;
    const roundEl = document.createElement("div");
    roundEl.className = "bracket-round";
    const title = document.createElement("h4");
    title.textContent = `Round ${idx + 1}`;
    roundEl.appendChild(title);
    const matchesEl = document.createElement("div");
    matchesEl.className = "bracket-matches";

    for (const entry of round) {
      const m = entry.match_id ? (st.matches || {})[entry.match_id] : null;
      const box = document.createElement("div");
      box.className = "bracket-match";
      if (entry.status === "bye" || !entry.player2_id) {
        box.innerHTML = `<strong>${escapeHtml(nameOf(entry.player1_id))}</strong><div class="small muted">Bye</div>`;
      } else {
        const status = m ? m.status : entry.status;
        let line = `${m ? `${m.p1_wins} — ${m.p2_wins}` : ""}`;
        let extra = "";
        if (status === "finished" && m && m.winner_id) {
          extra = `<div class="small muted">Winner: ${escapeHtml(nameOf(m.winner_id))}</div>`;
        } else if (status === "pending") {
          extra = `<div class="small muted">Upcoming</div>`;
        } else if (status === "active") {
          extra = `<div class="small muted">In progress</div>`;
        }
        box.innerHTML = `<strong>${escapeHtml(nameOf(entry.player1_id))} vs ${escapeHtml(nameOf(entry.player2_id))}</strong>` +
          (line ? `<div class="small">${line}</div>` : "") + extra;
      }
      matchesEl.appendChild(box);
    }
    roundEl.appendChild(matchesEl);
    container.appendChild(roundEl);
  });
}

// ---------- WHACK-A-MOLE ----------
let wamRoundEnd = null;
let wamScore = 0;
let wamGrid = [];

function wamInit() {
  wamScore = 0;
  const grid = document.getElementById("wam-grid");
  grid.innerHTML = "";
  wamGrid = [];
  for (let i = 0; i < 144; i++) {
    const hole = document.createElement("div");
    hole.className = "mole-hole";
    hole.addEventListener("click", () => wamWhack(i));
    grid.appendChild(hole);
    wamGrid.push(hole);
  }
  if (moleTimer) clearInterval(moleTimer);
  moleTimer = setInterval(wamTick, 500);
}

function setScore(score) {
  wamScore = score;
  const el = document.getElementById("wam-score");
  if (el) el.textContent = score;
}

function wamTick() {
  const timer = document.getElementById("wam-timer");
  if (!timer) return;
  if (!wamRoundEnd) {
    timer.textContent = "--:--";
    return;
  }
  const left = Math.max(0, Math.floor((wamRoundEnd - Date.now()) / 1000));
  const mins = Math.floor(left / 60);
  const secs = left % 60;
  timer.textContent = `${mins}:${String(secs).padStart(2, "0")}`;
}

function highlightMole(holeIndex) {
  for (const hole of wamGrid) hole.classList.remove("active", "whacked");
  const hole = wamGrid[holeIndex];
  if (hole) hole.classList.add("active");
}

function clearMole(holeIndex) {
  const hole = wamGrid[holeIndex];
  if (!hole) return;
  hole.classList.remove("active");
  hole.classList.add("whacked");
  setTimeout(() => hole.classList.remove("whacked"), 200);
}

function wamWhack(holeIndex) {
  json(`/api/whackamole/${encodeURIComponent(gid)}/whack`, {
    method: "POST",
    body: { hole_index: holeIndex },
  }).then((res) => {
    setScore(res.score);
    clearMole(holeIndex);
  }).catch(() => {
    // Missing mole or round not active — ignore expected misses.
  });
}

function renderWhackamoleState(st) {
  const status = document.getElementById("wam-status");
  if (!status) return;
  if (st.round_active) {
    wamRoundEnd = Date.now() + (st.time_remaining || 0) * 1000;
    status.textContent = "Round active — click the moles!";
  } else {
    wamRoundEnd = null;
    for (const hole of wamGrid) hole.classList.remove("active", "whacked");
    if (st.winner && st.winner.score > 0) {
      status.textContent = `Round over — winner: ${st.winner.nickname} (${st.winner.score} pts)`;
    } else {
      status.textContent = "Waiting for round to start…";
    }
  }
  wamTick();
}
