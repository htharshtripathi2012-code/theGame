/* Shared helpers for Game Host */

async function json(path, { method = "GET", body } = {}) {
  const opts = { method, headers: {} };
  if (body !== undefined) {
    opts.headers["Content-Type"] = "application/json";
    opts.body = JSON.stringify(body);
  }
  const res = await fetch(path, opts);
  const data = await res.json().catch(() => ({}));
  if (!res.ok) {
    const err = new Error(data.error || data.detail || res.statusText || "Request failed");
    err.status = res.status;
    throw err;
  }
  return data;
}

function escapeHtml(value) {
  const div = document.createElement("div");
  div.textContent = value == null ? "" : String(value);
  return div.innerHTML;
}

function showAlert(type, message, containerId = "alert-container") {
  const container = document.getElementById(containerId);
  if (!container) return;
  const el = document.createElement("div");
  el.className = `alert ${type}`;
  el.textContent = message;
  container.innerHTML = "";
  container.appendChild(el);
  setTimeout(() => {
    if (el.parentNode === container) el.remove();
  }, 5000);
}

function showPopup(title, message) {
  document.querySelectorAll(".popup-overlay").forEach((el) => el.remove());
  const overlay = document.createElement("div");
  overlay.className = "popup-overlay";
  overlay.setAttribute("role", "dialog");
  overlay.setAttribute("aria-modal", "true");

  const box = document.createElement("div");
  box.className = "popup-box";
  const h = document.createElement("h3");
  h.textContent = title || "Notice";
  const p = document.createElement("p");
  p.className = "popup-message";
  p.textContent = message || "";
  const actions = document.createElement("div");
  actions.className = "popup-actions";
  const ok = document.createElement("button");
  ok.type = "button";
  ok.className = "btn-primary";
  ok.textContent = "OK";
  ok.addEventListener("click", () => overlay.remove());
  actions.appendChild(ok);
  box.appendChild(h);
  box.appendChild(p);
  box.appendChild(actions);
  overlay.appendChild(box);
  overlay.addEventListener("click", (e) => { if (e.target === overlay) overlay.remove(); });
  document.body.appendChild(overlay);
  ok.focus();
}

function clearAlert(containerId = "alert-container") {
  const container = document.getElementById(containerId);
  if (container) container.innerHTML = "";
}

function setButtonLoading(button, loading) {
  if (!button) return;
  button.disabled = loading;
  button.classList.toggle("btn-loading", loading);
}

const TYPE_NAMES = {
  bingo: "Bingo",
  tictactoe: "Tic-Tac-Toe",
  whackamole: "Whack-a-Mole",
};
