// Shared Menu button and submenus for the site header (every page).
(function () {
  "use strict";
  const button = document.querySelector(".site-header .menu-toggle");
  const nav = document.getElementById("site-nav");
  if (!nav) return;
  nav.classList.add("nav-js");
  const groups = Array.from(nav.querySelectorAll(".nav-group"));
  // Desktop CSS also opens submenus on hover/focus. Keep the announced state
  // aligned with what is visible, including when the viewport changes.
  const syncExpanded = () => requestAnimationFrame(() => {
    groups.forEach((group) => {
      const submenu = group.querySelector(".nav-sub");
      const toggle = group.querySelector(".nav-sub-toggle");
      if (submenu && toggle) toggle.setAttribute("aria-expanded", String(submenu.getClientRects().length > 0));
    });
  });
  const setGroup = (group, open) => {
    group.classList.toggle("open", open);
    group.classList.toggle("dismissed", !open && group.contains(document.activeElement));
    const toggle = group.querySelector(".nav-sub-toggle");
    if (toggle) toggle.setAttribute("aria-expanded", String(open));
  };
  const closeGroups = (except) => groups.forEach((g) => { if (g !== except) setGroup(g, false); });
  const close = () => {
    closeGroups();
    if (button) { nav.classList.remove("open"); button.setAttribute("aria-expanded", "false"); }
  };
  if (button) button.addEventListener("click", () => button.setAttribute("aria-expanded", String(nav.classList.toggle("open"))));
  groups.forEach((group) => {
    const toggle = group.querySelector(".nav-sub-toggle");
    if (!toggle) return;
    toggle.addEventListener("click", (event) => {
      event.stopPropagation();
      const open = !group.classList.contains("open");
      closeGroups(group);
      setGroup(group, open);
    });
    // Leaving a group with the keyboard closes it; Escape keeps it shut until the pointer or focus leaves.
    group.addEventListener("focusout", (event) => { if (!group.contains(event.relatedTarget)) { setGroup(group, false); group.classList.remove("dismissed"); } });
    group.addEventListener("mouseleave", () => group.classList.remove("dismissed"));
    group.addEventListener("focusin", () => group.classList.remove("dismissed"));
    for (const event of ["mouseenter", "mouseleave", "focusin", "focusout"]) {
      group.addEventListener(event, syncExpanded);
    }
  });
  window.addEventListener("resize", syncExpanded);
  nav.querySelectorAll("a").forEach((link) => link.addEventListener("click", close));
  document.addEventListener("click", (event) => { if (!nav.contains(event.target)) closeGroups(); });
  document.addEventListener("keydown", (event) => {
    if (event.key !== "Escape") return;
    const open = groups.find((g) => g.classList.contains("open") || g.contains(document.activeElement));
    if (open && window.matchMedia("(min-width: 1340px)").matches) {
      const toggle = open.querySelector(".nav-sub-toggle");
      if (toggle && open.contains(document.activeElement)) toggle.focus();
      setGroup(open, false);
      return;
    }
    const wasOpen = nav.classList.contains("open");
    close();
    if (wasOpen && button) button.focus();
  });
})();

// v1.0.0 upgrade banner (block 21,000): countdown before the fork, a short notice for a day after it,
// then nothing. Not in /admin or on /upgrade/ itself; "Hide" keeps it away for 24 hours.
(function () {
  "use strict";
  const FORK = 21000, AFTER = 720, KEY = "mzUpgradeHiddenUntil";
  const header = document.querySelector(".site-header");
  const nav = document.getElementById("site-nav");
  if (!header || !nav || nav.getAttribute("aria-label") !== "Primary navigation" || location.pathname.startsWith("/upgrade/")) return;
  try { if (Number(localStorage.getItem(KEY) || 0) > Date.now()) return; } catch { /* storage blocked: show it */ }
  fetch("/api/v1/network/upgrade/", { headers: { Accept: "application/json" } })
    .then((r) => (r.ok ? r.json() : null))
    .then((body) => {
      const d = body && body.data;
      if (!d || !Number.isInteger(d.height) || d.fork_height !== FORK || d.height >= FORK + AFTER) return;
      const bar = document.createElement("div");
      bar.className = "upgrade-banner" + (d.active ? " active" : "");
      bar.setAttribute("role", "region");
      bar.setAttribute("aria-label", "Network upgrade");
      const text = document.createElement("p");
      if (d.active) {
        text.textContent = "The v1.0.0 network upgrade is active. If your wallet stopped syncing, update it to v1.0.0; your coins are safe. ";
      } else {
        const days = Math.max(0, (d.estimated_at * 1000 - Date.now()) / 86400000);
        const when = days < 1 ? `about ${Math.max(1, Math.round(days * 24))} hours` : `about ${Math.round(days)} day${Math.round(days) === 1 ? "" : "s"}`;
        const strong = document.createElement("strong");
        strong.textContent = `Network upgrade in ${d.blocks_left.toLocaleString("en")} blocks (${when}). `;
        text.append(strong, "Update your wallet and node to v1.0.0 before block 21,000. Pool miners need to do nothing. ");
      }
      const link = document.createElement("a");
      link.href = "/upgrade/";
      link.textContent = "What to do";
      text.append(link);
      const hide = document.createElement("button");
      hide.type = "button";
      hide.className = "upgrade-hide";
      hide.textContent = "Hide";
      hide.setAttribute("aria-label", "Hide the upgrade notice for a day");
      hide.addEventListener("click", () => { bar.remove(); try { localStorage.setItem(KEY, String(Date.now() + 86400000)); } catch { /* fine */ } });
      bar.append(text, hide);
      // The landing page and guides have an in-content destination so a delayed
      // API reply cannot push the first screen down after it has been painted.
      const slot = document.querySelector("[data-upgrade-slot]");
      if (slot) slot.replaceChildren(bar);
      else header.before(bar);
    })
    .catch(() => {});
})();

// Referral programme, on every page. A ?ref=CODE link is remembered first-touch for 90 days in a
// cookie shared by *.monzero.org (so the airdrop and wallet pages can credit the inviter), and the
// visit is counted once. The visitor's own public XMZ address is remembered the same way once they
// give it (airdrop, referral box), to fill in forms and build their own referral link. Only public
// addresses and codes; never keys or recovery words.
(function () {
  "use strict";
  const DAY = 86400, CODE = /^[A-Za-z0-9]{8}$/, ADDR = /^[1-9A-HJ-NP-Za-km-z]{95,106}$/;
  const domain = /(^|\.)monzero\.org$/.test(location.hostname) ? "; domain=.monzero.org" : "";
  const getCookie = (k) => { const m = document.cookie.match(new RegExp("(?:^|; )" + k + "=([^;]*)")); return m ? decodeURIComponent(m[1]) : ""; };
  const setCookie = (k, v, days) => { document.cookie = `${k}=${encodeURIComponent(v)}; max-age=${days * DAY}; path=/; SameSite=Lax${location.protocol === "https:" ? "; Secure" : ""}${domain}`; };
  const store = { get(k) { try { return localStorage.getItem(k) || ""; } catch { return ""; } }, set(k, v) { try { localStorage.setItem(k, v); } catch { /* private mode */ } } };

  const ref = () => { const r = getCookie("mz_ref") || store.get("monzero_airdrop_ref"); return CODE.test(r) ? r : ""; };
  const address = () => { const a = getCookie("mz_addr") || store.get("monzero_address"); return ADDR.test(a) ? a : ""; };
  const setAddress = (a) => { a = String(a || "").trim(); if (!ADDR.test(a)) return false; setCookie("mz_addr", a, 365); store.set("monzero_address", a); return true; };
  window.MonzeroRef = { ref, address, setAddress };

  const incoming = new URLSearchParams(location.search).get("ref") || "";
  if (CODE.test(incoming) && !ref()) {
    setCookie("mz_ref", incoming, 90);
    store.set("monzero_airdrop_ref", incoming);
    fetch("/airdrop/api.php?action=ref_visit", { method: "POST", headers: { "Content-Type": "application/json" }, credentials: "omit", body: JSON.stringify({ ref: incoming }) }).catch(() => {});
  }

  // <div data-ref-block></div>: "share your link" box (filled in here).
  const blocks = document.querySelectorAll("[data-ref-block]");
  if (!blocks.length) return;
  const el = (tag, cls, text) => { const e = document.createElement(tag); if (cls) e.className = cls; if (text) e.textContent = text; return e; };
  async function render(box) {
    box.replaceChildren();
    box.classList.add("ref-box");
    box.append(el("p", "ref-title", "Share Monzero, earn XMZ"));
    const a = address();
    if (!a) {
      box.append(el("p", "ref-text", "Paste your XMZ address to get your personal link. Every unique visitor and every friend who joins the airdrop through it earns you XMZ."));
      const form = el("form", "ref-form");
      const input = el("input"); input.placeholder = "Your XMZ address (starts with F…)"; input.setAttribute("aria-label", "Your XMZ address"); input.spellcheck = false; input.autocomplete = "off";
      const btn = el("button", "ref-btn", "Get my link"); btn.type = "submit";
      const err = el("p", "ref-error"); err.setAttribute("role", "alert");
      form.append(input, btn);
      form.addEventListener("submit", (e) => { e.preventDefault(); if (setAddress(input.value)) render(box); else err.textContent = "That does not look like an XMZ address."; });
      box.append(form, err);
      return;
    }
    let data = null;
    try { data = await fetch("/airdrop/api.php?action=ref_link&address=" + encodeURIComponent(a), { credentials: "omit" }).then((r) => r.json()); } catch { /* offline */ }
    if (!data || !data.joined) {
      box.append(el("p", "ref-text", "Join the airdrop with your address to unlock your referral link. It takes a minute."));
      const go = el("a", "ref-btn", "Join the airdrop"); go.href = "/airdrop/#join"; box.append(go);
      return;
    }
    const link = `${location.origin}/airdrop/?ref=${data.ref_code}`;
    box.append(el("p", "ref-text", "Your link. You earn for unique visitors and for friends who join and verify."));
    const row = el("div", "ref-row");
    const input = el("input"); input.readOnly = true; input.value = link; input.setAttribute("aria-label", "Your referral link");
    const copy = el("button", "ref-btn", "Copy"); copy.type = "button";
    copy.addEventListener("click", async () => { try { await navigator.clipboard.writeText(link); copy.textContent = "Copied"; } catch { input.select(); } setTimeout(() => (copy.textContent = "Copy"), 1500); });
    const x = el("a", "ref-btn ref-secondary", "Post on X");
    x.href = "https://twitter.com/intent/tweet?text=" + encodeURIComponent("Tag your crypto friend and join the Monzero airdrop: private, CPU-mined XMZ. " + link + " #Monzero #XMZ #airdrop");
    x.target = "_blank"; x.rel = "noopener";
    row.append(input, copy, x);
    box.append(row);
  }
  blocks.forEach(render);
})();
