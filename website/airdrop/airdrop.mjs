// Monzero community airdrop — dashboard logic. No seed/keys ever; only the public address and
// a secret dashboard token kept in this browser's localStorage.
const API = "/airdrop/api.php";
const TOKEN_KEY = "monzero_airdrop_token";
const TOKEN_AT_KEY = "monzero_airdrop_token_at";   // when the token was last replaced (ms)
const TOKEN_MAX_AGE = 30 * 86400e3;
const REF_KEY = "monzero_airdrop_ref";
const DEVICE_KEY = "monzero_airdrop_device";   // random, stays when switching address: one entry per person
const $ = (id) => document.getElementById(id);
const cookie = (k) => { const m = document.cookie.match(new RegExp("(?:^|; )" + k + "=([^;]*)")); return m ? decodeURIComponent(m[1]) : ""; };
const ADDR_RE = /^[1-9A-HJ-NP-Za-km-z]{95,106}$/;
// The site remembers the visitor's address (mz_addr) and inviter (mz_ref) across monzero.org (site-nav.js).
function rememberAddress(a) {
  if (!ADDR_RE.test(a)) return;
  document.cookie = `mz_addr=${encodeURIComponent(a)}; max-age=${365 * 86400}; path=/; SameSite=Lax${location.protocol === "https:" ? "; Secure" : ""}${/(^|\.)monzero\.org$/.test(location.hostname) ? "; domain=.monzero.org" : ""}`;
  try { localStorage.setItem("monzero_address", a); } catch { /* private mode */ }
}
function knownAddress() { let a = cookie("mz_addr"); try { a = a || localStorage.getItem("monzero_address") || ""; } catch { /* */ } return ADDR_RE.test(a) ? a : ""; }
function knownRef() { const r = ls.get(REF_KEY) || cookie("mz_ref"); return /^[A-Za-z0-9]{8}$/.test(r || "") ? r : ""; }
let CFG = null, BOT = "Monzero_bot";

const ls = {
  get(k) { try { return localStorage.getItem(k); } catch { return null; } },
  set(k, v) { try { localStorage.setItem(k, v); } catch { /* private mode */ } },
  del(k) { try { localStorage.removeItem(k); } catch { /* ignore */ } },
};

function device() {
  let d = ls.get(DEVICE_KEY);
  if (!/^[a-f0-9]{32}$/.test(d || "")) {
    const b = new Uint8Array(16); crypto.getRandomValues(b);
    d = Array.from(b, (x) => x.toString(16).padStart(2, "0")).join("");
    ls.set(DEVICE_KEY, d);
  }
  return d;
}

// Best-effort device fingerprint (first-party, no library; only one hash ever leaves the page).
// Unlike the random device id it survives clearing storage, so the team can SEE when several
// entries come from the same machine. It is a review hint only, never an automatic block, and it
// returns "" when unavailable (private mode / blocked canvas) — which is treated as "no signal".
let fpCache = null;
async function fingerprint() {
  if (fpCache !== null) return fpCache;
  try {
    const n = navigator, s = screen;
    const bits = [
      n.userAgent, n.platform, n.language, (n.languages || []).join(","),
      n.hardwareConcurrency || "", n.deviceMemory || "", n.maxTouchPoints || "",
      s.width + "x" + s.height + "x" + (s.colorDepth || ""), window.devicePixelRatio || "",
      Intl.DateTimeFormat().resolvedOptions().timeZone || "", new Date().getTimezoneOffset(),
    ];
    try {
      const c = document.createElement("canvas"); c.width = 220; c.height = 40;
      const g = c.getContext("2d");
      g.textBaseline = "top"; g.font = "14px 'Arial'";
      g.fillStyle = "#f60"; g.fillRect(0, 0, 120, 20);
      g.fillStyle = "#069"; g.fillText("Monzero airdrop ✨", 2, 4);
      g.fillStyle = "rgba(102,0,255,0.7)"; g.fillText("Monzero airdrop ✨", 4, 6);
      bits.push(c.toDataURL());
    } catch { /* canvas blocked */ }
    try {
      const gl = document.createElement("canvas").getContext("webgl");
      const dbg = gl && gl.getExtension("WEBGL_debug_renderer_info");
      if (dbg) bits.push(gl.getParameter(dbg.UNMASKED_VENDOR_WEBGL), gl.getParameter(dbg.UNMASKED_RENDERER_WEBGL));
    } catch { /* no webgl */ }
    const buf = await crypto.subtle.digest("SHA-256", new TextEncoder().encode(bits.join("‖")));
    fpCache = [...new Uint8Array(buf)].map((b) => b.toString(16).padStart(2, "0")).join("");
  } catch { fpCache = ""; }
  return fpCache;
}

async function api(action, { method = "GET", body = null, query = {} } = {}) {
  const q = new URLSearchParams({ action, ...query }).toString();
  const res = await fetch(`${API}?${q}`, {
    method, cache: "no-store", credentials: "omit",
    headers: body ? { "Content-Type": "application/json" } : {},
    body: body ? JSON.stringify(body) : null,
  });
  let data = {};
  try { data = await res.json(); } catch { /* empty */ }
  if (!res.ok) throw Object.assign(new Error(data.error || "Something went wrong. Try again."), { status: res.status });
  return data;
}

function fmtPool(n) { return n > 0 ? (Number.isInteger(n) ? n.toLocaleString() : n.toLocaleString(undefined, { maximumFractionDigits: 4 })) + " XMZ" : "to be announced"; }

const TWEETS = {
  friend: (l) => `Tag your crypto bro and join the Monzero airdrop 👇\n${l}\n#Monzero #XMZ #airdrop`,
  exchange: (l) => `Tag the exchange where you want to see $XMZ listed, and join the Monzero airdrop 👇\n${l}\n#Monzero #XMZ`,
};
const tweetUrl = (text) => `https://twitter.com/intent/tweet?text=${encodeURIComponent(text)}`;
function setTweets(link) {
  for (const k of Object.keys(TWEETS)) { const a = $(`tw-${k}-go`), q = $(`tw-${k}`); if (a) a.href = tweetUrl(TWEETS[k](link)); if (q) q.textContent = TWEETS[k](link); }
}

function shareText(refLink) {
  return `I'm earning @${CFG?.x || "MonzeroXMZ"} (XMZ) in the Monzero community airdrop — private, CPU-mined digital cash. No premine, no ICO. Join from zero: ${refLink} #Monzero #XMZ #privacy #RandomX`;
}

const TASKS = [
  { key: "wallet", title: "Create a wallet", desc: "Your XMZ address is registered. This reward unlocks once you verify Telegram or mining." },
  { key: "telegram", title: "Join the Telegram", desc: "Join the channel, then verify in one tap." },
  { key: "mining", title: "Mine XMZ", desc: "Mine on the pool on 7 different days during the campaign (they don't have to be in a row). Highest reward — real work for the network." },
  { key: "forum_post", title: "Join the forum & post", desc: "Sign up to the Monzero forum and make your first genuine post. A mod checks it.", review: true, openHref: "/community/board/", openLabel: "Open the forum ↗", placeholder: "Your forum username or post link" },
  { key: "forum_active", title: "Stay active on the forum", desc: "Over a week, make 5+ real posts (no spam). A mod reviews them for quality.", review: true, openHref: "/community/board/", openLabel: "Open the forum ↗", placeholder: "Your forum username" },
  { key: "run_node", title: "Run a node", desc: "Run your own Monzero node to strengthen the network, then submit its address. A mod verifies it's live.", review: true, openHref: "/mining/", openLabel: "Node setup \u2197", placeholder: "Your node IP or host, e.g. 203.0.113.9:6174" },
  { key: "x_tag_friend", title: "X: tag a friend", desc: "Post your airdrop link on X and tag a friend who'd like Monzero. Paste the link to your post.", review: true, openLabel: "Post on X ↗", placeholder: "Paste your X post link", tweet: "friend" },
  { key: "x_tag_exchange", title: "X: tag an exchange", desc: "Post your airdrop link on X and tag the exchange where you'd like to see XMZ listed. Paste the link to your post.", review: true, openLabel: "Post on X ↗", placeholder: "Paste your X post link", tweet: "exchange" },
  { key: "share_x", title: "Share on X", desc: "Post about Monzero on X and paste the link. A moderator approves it.", review: true, openLabel: "Open X ↗", placeholder: "Paste your X post link" },
  { key: "share_instagram", title: "Share on Instagram", desc: "Post about Monzero on Instagram and paste the link. A moderator approves it.", review: true, openLabel: "Open Instagram ↗", placeholder: "Paste your Instagram post link" },
];

function badge(status) {
  if (status === "done" || status === "approved") return '<span class="ad-badge done">Done</span>';
  if (status === "pending") return '<span class="ad-badge pending">In review</span>';
  return '<span class="ad-badge">To do</span>';
}

function render(status, token) {
  $("ad-register").hidden = true;
  $("ad-dash").hidden = false;
  $("ad-total").textContent = status.earned;
  { const l = $("ad-score-label"); if (l) l.textContent = status.disqualified ? "This entry has been disqualified" :
      `XMZ earned · tasks ${status.task_earned}/${status.cap}` + (status.promo_bonus ? ` + invite bonus ${status.promo_bonus}` : "") + ` + referrals ${status.referral_earned}/${status.referral_cap}` + (status.visit_earned ? ` + visits ${status.visit_earned}` : "") + (status.adjustment ? ` ${status.adjustment > 0 ? "+" : "−"} ${Math.abs(status.adjustment)} adjustment` : ""); }
  $("ad-myaddr").textContent = status.address;
  const refLink = `${location.origin}/airdrop/?ref=${status.ref_code}`;
  $("ad-reflink").value = refLink;
  $("ad-refcount").textContent = `${status.referrals} (${status.referral_earned}/${status.referral_cap} XMZ)`;
  $("ad-refpts").textContent = (CFG?.rewards?.referral ?? 0.5);
  $("ad-refpct").textContent = status.ref_bonus_pct ?? 5;
  $("ad-promopct2").textContent = status.promo_bonus_pct ?? 10;
  $("ad-visits").textContent = status.ref_visits ?? 0;
  $("ad-visit-note").hidden = !(CFG?.ref_visit_pool_xmz > 0);
  setTweets(refLink);
  // one-tap sharing of the referral link
  { const msg = "Join the Monzero airdrop and earn XMZ — private, CPU-mined crypto, no premine. Use my link:";
    const enc = encodeURIComponent, L = refLink;
    const sx = $("ad-share-x"), stg = $("ad-share-tg"), swa = $("ad-share-wa"), sn = $("ad-share-native");
    if (sx) sx.href = `https://twitter.com/intent/tweet?text=${enc(msg + " " + L + " #Monzero #XMZ #airdrop")}`;
    if (stg) stg.href = `https://t.me/share/url?url=${enc(L)}&text=${enc(msg)}`;
    if (swa) swa.href = `https://wa.me/?text=${enc(msg + " " + L)}`;
    if (sn && navigator.share) { sn.hidden = false; sn.onclick = () => { navigator.share({ title: "Monzero airdrop", text: msg, url: L }).catch(() => {}); }; }
  }

  const t = status.tasks, rw = status.rewards || (CFG?.rewards || {});
  const cards = TASKS.map((task) => {
    const st = t[task.key];
    const reward = rw[task.key] ?? 0;
    let act = "";
    if (task.key === "telegram" && st !== "done") {
      act = `<a class="btn primary" href="https://t.me/${BOT}?start=${status.tg_code}" target="_blank" rel="noopener">Verify on Telegram ↗</a>
             <button class="btn" data-refresh>I've joined — refresh</button>`;
    } else if (task.key === "mining" && st !== "done") {
      act = `<p class="msg">Active days: <b>${status.mining_days || 0} / ${status.mining_days_required || 7}</b></p>
             <a class="btn primary" href="https://pool.monzero.org/" target="_blank" rel="noopener">Start mining ↗</a>
             <button class="btn" data-refresh>Check mining</button>`;
    } else if (task.review && st === "todo") {
      const href = task.tweet ? tweetUrl(TWEETS[task.tweet](refLink))
        : task.key === "share_x" ? `https://twitter.com/intent/tweet?text=${encodeURIComponent(shareText(refLink))}`
        : task.key === "share_instagram" ? `https://instagram.com/${CFG?.instagram || "monzeroxmz"}`
        : (task.openHref || "#");
      const field = task.long
        ? `<textarea data-url="${task.key}" rows="3" placeholder="${task.placeholder}"></textarea>`
        : `<input data-url="${task.key}" placeholder="${task.placeholder}">`;
      act = `<a class="btn" href="${href}" target="_blank" rel="noopener">${task.openLabel}</a>
             <div class="share-in">${field}<button class="btn primary" data-share="${task.key}">Submit</button></div>
             <p class="msg" data-msg="${task.key}"></p>`;
    }
    return `<article class="ad-task ${st === "done" || st === "approved" ? "done" : ""}">
      <div class="ad-task-top"><h3>${task.title}</h3>${badge(st)}</div>
      <p>${task.desc}</p>
      <div class="ad-task-top"><span class="pts">${(st === "done" || st === "approved") ? reward + " XMZ" : "+" + reward + " XMZ"}</span></div>
      ${act ? `<div class="act">${act}</div>` : ""}
    </article>`;
  }).join("");
  $("ad-tasks").innerHTML = cards;

  // wire the dynamic buttons (no inline handlers — CSP safe)
  $("ad-tasks").querySelectorAll("[data-refresh]").forEach((b) => b.addEventListener("click", () => refresh(token)));
  $("ad-tasks").querySelectorAll("[data-share]").forEach((b) => b.addEventListener("click", () => submitShare(token, b.getAttribute("data-share"))));
}

async function submitShare(token, task) {
  const input = $("ad-tasks").querySelector(`[data-url="${task}"]`);
  const msg = $("ad-tasks").querySelector(`[data-msg="${task}"]`);
  if (!input) return;
  msg.textContent = "Submitting…"; msg.classList.remove("err");
  try {
    const r = await api("submit", { method: "POST", body: { token, task, detail: input.value.trim(), device: device(), fp: await fingerprint() } });
    render(r.status, token);
  } catch (e) { msg.textContent = e.message; msg.classList.add("err"); }
}

async function refresh(token) {
  try {
    const r = await api("status", { method: "POST", body: { token, device: device(), fp: await fingerprint() } });
    render(r.status, token);
  } catch (e) {
    // Only an unknown token is forgotten. It is the one way into this dashboard, so a lost
    // connection or a server error must not delete it.
    if (e.status === 404) {
      const stored = ls.get(TOKEN_KEY);
      if (stored && stored !== token) return refresh(stored);   // replaced in another tab
      ls.del(TOKEN_KEY); ls.del(TOKEN_AT_KEY); showRegister(); return;
    }
    if (!$("ad-dash").hidden) return;                            // keep showing what is there
    showRegister();
    $("ad-register").hidden = false;                             // the message is inside it
    $("ad-register-error").textContent = "Your dashboard could not be loaded. Reload the page to try again.";
  }
}

// Replace the token every 30 days, and once for tokens from when it was sent in the address. The old
// one works until the new one is first used, so a failure here changes nothing.
async function renewToken(token) {
  if (Date.now() - Number(ls.get(TOKEN_AT_KEY) || 0) < TOKEN_MAX_AGE) return token;
  try {
    const r = await api("rotate", { method: "POST", body: { token } });
    ls.set(TOKEN_KEY, r.token);
    if (ls.get(TOKEN_KEY) !== r.token) return token;             // storage refused it: keep the old one
    ls.set(TOKEN_AT_KEY, String(Date.now()));
    return r.token;
  } catch { return token; }
}

function showRegister() {
  $("ad-dash").hidden = true;
  const open = !!(CFG && CFG.live && !CFG.full);
  $("ad-register").hidden = !open;
  if (open && !$("ad-address").value) $("ad-address").value = knownAddress();
  const invited = !!knownRef();
  $("ad-invited").hidden = !invited;
  $("ad-promo-pct").textContent = CFG?.promo_bonus_pct ?? 10;
  if (CFG && !CFG.live) $("ad-register-error").textContent = "The airdrop isn't open right now — check back soon.";
  else if (CFG && CFG.full) $("ad-register-error").textContent = "This round's budget is fully committed, so new entries are closed.";
}

function fmtEnd(ts) {
  if (!ts) return "—";
  try { return new Date(ts * 1000).toLocaleDateString(undefined, { year: "numeric", month: "short", day: "numeric", timeZone: "UTC" }); } catch { return "—"; }
}

async function registerFlow() {
  const addr = $("ad-address").value.trim();
  const err = $("ad-register-error");
  err.textContent = "";
  if (!addr) { err.textContent = "Enter your XMZ address."; return; }
  $("ad-join-btn").disabled = true;
  try {
    const ref = knownRef();
    const r = await api("register", { method: "POST", body: { address: addr, ref, device: device(), fp: await fingerprint() } });
    if (r.token) { ls.set(TOKEN_KEY, r.token); ls.set(TOKEN_AT_KEY, String(Date.now())); }
    rememberAddress(addr);
    const token = r.token || ls.get(TOKEN_KEY);
    ls.del(REF_KEY);
    if (!r.token && !token) { await startProof(addr); return; }
    if (r.existing) await refresh(token); else render(r.status, token);
  } catch (e) { err.textContent = e.message; }
  finally { $("ad-join-btn").disabled = false; }
}

// The address has an entry but this browser does not hold its token (another device, cleared
// storage, or somebody else entered it): the owner signs a message in the wallet and gets it back.
let proofAddress = "";
async function startProof(addr) {
  const { message } = await api("prove_start", { method: "POST", body: { address: addr } });
  proofAddress = addr;
  $("ad-prove-msg").value = message; $("ad-prove-sig").value = ""; $("ad-prove-error").textContent = "";
  $("ad-prove").hidden = false;
  $("ad-prove").scrollIntoView({ behavior: "smooth", block: "nearest" });
}
async function proveFlow() {
  const err = $("ad-prove-error"), btn = $("ad-prove-btn");
  err.textContent = "";
  const signature = $("ad-prove-sig").value.trim();
  if (!signature) { err.textContent = "Paste the signature from your wallet."; return; }
  btn.disabled = true;
  try {
    const r = await api("prove", { method: "POST", body: { address: proofAddress, message: $("ad-prove-msg").value, signature, ref: knownRef(), device: device(), fp: await fingerprint() } });
    ls.set(TOKEN_KEY, r.token); ls.set(TOKEN_AT_KEY, String(Date.now()));
    rememberAddress(proofAddress);
    $("ad-prove").hidden = true;
    render(r.status, r.token);
  } catch (e) { err.textContent = e.message; }
  finally { btn.disabled = false; }
}

async function loadLeaderboard() {
  try {
    const { leaderboard } = await api("leaderboard");
    $("ad-board").innerHTML = leaderboard.length
      ? leaderboard.map((e) => `<li><span class="addr">${e.address}</span><span class="pts">${e.xmz} XMZ</span></li>`).join("")
      : '<li class="ad-muted">Be the first — complete a task to appear here.</li>';
  } catch { $("ad-board").innerHTML = '<li class="ad-muted">Leaderboard unavailable.</li>'; }
}

const TASK_NAMES = { wallet: "Create a wallet", telegram: "Join the Telegram", mining: "Mine for 7 days", forum_post: "Post on the forum",
  forum_active: "Stay active on the forum", run_node: "Run a node", x_tag_friend: "X: tag a friend", x_tag_exchange: "X: tag an exchange",
  share_x: "Share on X", share_instagram: "Share on Instagram", referral: "Each verified friend" };
function renderEarn() {
  const ul = $("ad-earn"); if (!ul || !CFG?.rewards) return;
  ul.replaceChildren(...Object.entries(CFG.rewards).filter(([, v]) => v > 0).sort((a, b) => b[1] - a[1]).map(([k, v]) => {
    const li = document.createElement("li"); const n = document.createElement("span"); const x = document.createElement("strong");
    n.textContent = TASK_NAMES[k] || k; x.textContent = `${v} XMZ`; li.append(n, x); return li;
  }));
}

async function loadFund() {
  try {
    const f = await api("fund");
    if (!f.address) return;
    $("fund").hidden = false;
    $("ad-fund-address").textContent = f.address;
    $("ad-fund-balance").textContent = f.balance_xmz === null ? "Updating soon" : `${f.balance_xmz.toLocaleString(undefined, { maximumFractionDigits: 4 })} XMZ`;
    $("ad-fund-updated").textContent = f.updated_at ? `as of ${new Date(f.updated_at * 1000).toLocaleString(undefined, { dateStyle: "medium", timeStyle: "short" })}` : "";
    $("ad-fund-copy").addEventListener("click", async () => { try { await navigator.clipboard.writeText(f.address); $("ad-fund-copy").textContent = "Copied"; } catch { /* select manually */ } });
  } catch { /* fund not configured */ }
}

async function loadPayouts() {
  let rep = null;
  try { const r = await fetch("/airdrop/payouts.json", { cache: "no-store" }); if (r.ok) rep = await r.json(); } catch { /* none yet */ }
  if (!rep || !Array.isArray(rep.rounds) || !rep.rounds.length) return;
  const box = $("ad-payouts"); box.replaceChildren();
  const sum = document.createElement("p"); sum.className = "dl-section-intro";
  sum.textContent = `${rep.total_xmz.toLocaleString(undefined, { maximumFractionDigits: 2 })} XMZ paid so far.`;
  const list = document.createElement("ul"); list.className = "ad-payout-list";
  for (const r of rep.rounds) {
    const li = document.createElement("li");
    const d = document.createElement("strong"); d.textContent = r.date;
    const t = document.createElement("span"); t.textContent = `${r.xmz.toLocaleString(undefined, { maximumFractionDigits: 4 })} XMZ to ${r.recipients} ${r.recipients === 1 ? "person" : "people"}`;
    const txs = document.createElement("span"); txs.className = "ad-txs";
    (r.tx_hashes || []).forEach((h) => { if (!/^[0-9a-f]{64}$/.test(h)) return; const a = document.createElement("a"); a.href = `/explorer/#/tx/${h}`; a.textContent = h.slice(0, 10) + "…"; txs.append(a); });
    li.append(d, t, txs); list.append(li);
  }
  box.append(sum, list);
}

async function init() {
  // capture a referral code from the URL before anything else
  const url = new URL(location.href);
  const ref = url.searchParams.get("ref");
  if (ref && /^[A-Za-z0-9]{8}$/.test(ref)) ls.set(REF_KEY, ref);

  try { CFG = await api("config"); } catch { CFG = { live: false, points: {} }; }
  $("ad-pool").textContent = fmtPool(CFG.pool_xmz || 0);
  $("ad-state").textContent = !CFG.live ? (CFG.ends_at && Date.now() / 1000 > CFG.ends_at ? "Ended" : "Not open yet") : CFG.full ? "Budget full" : "Open";
  $("ad-ends").textContent = fmtEnd(CFG.ends_at);
  $("ad-count").textContent = Number.isInteger(CFG.participants) ? CFG.participants.toLocaleString() : "—";
  $("ad-summary").hidden = false;
  renderEarn();
  setTweets(`${location.origin}/airdrop/`);
  loadFund();
  loadPayouts();
  try { const t = await fetch("/api/telegram/", { cache: "no-store" }).then((r) => r.json()); if (t && t.username) BOT = t.username; } catch { /* keep default */ }

  $("ad-register-form").addEventListener("submit", (e) => { e.preventDefault(); registerFlow(); });
  $("ad-reset").addEventListener("click", () => { ls.del(TOKEN_KEY); ls.del(TOKEN_AT_KEY); showRegister(); });
  $("ad-prove").addEventListener("submit", (e) => { e.preventDefault(); proveFlow(); });
  $("ad-prove-copy").addEventListener("click", async () => {
    try { await navigator.clipboard.writeText($("ad-prove-msg").value); $("ad-prove-copy").textContent = "Copied"; setTimeout(() => ($("ad-prove-copy").textContent = "Copy"), 1500); } catch { $("ad-prove-msg").select(); }
  });
  $("ad-refcopy").addEventListener("click", async () => {
    try { await navigator.clipboard.writeText($("ad-reflink").value); $("ad-refcopy").textContent = "Copied"; setTimeout(() => ($("ad-refcopy").textContent = "Copy"), 1500); } catch { $("ad-reflink").select(); }
  });

  // A token in the address is not used, and is removed from it.
  if (/^#[a-f0-9]{32}$/.test(location.hash)) history.replaceState(null, "", location.pathname + location.search);
  const token = ls.get(TOKEN_KEY);
  if (token) await refresh(await renewToken(token)); else showRegister();
  loadLeaderboard();
}

init();
