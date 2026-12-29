// Countdown to an exchange opening, shown in every <div data-listing-countdown hidden>.
// It only counts to the announced time. It never claims trading is live: that is recorded,
// after a check, in exchanges/catalog.json.
(function () {
  "use strict";
  var OPENS = Date.UTC(2026, 11, 28, 18, 0, 0);     // announced on the Xendris market page
  var HIDE = Date.UTC(2026, 11, 31, 0, 0, 0);       // the banner removes itself after this
  var URL_ = "https://xendris.com/trade/XMZ-USDT";
  var boxes = Array.prototype.slice.call(document.querySelectorAll("[data-listing-countdown]"));
  if (!boxes.length) return;
  function el(tag, text) { var n = document.createElement(tag); if (text) n.textContent = text; return n; }
  var views = boxes.map(function (box) {
    var text = el("p"), title = el("strong"), note = el("small"), clock = el("div"), link = el("a", "View market on Xendris"), cells = {};
    clock.className = "listing-clock"; clock.setAttribute("role", "timer"); clock.setAttribute("aria-label", "Time until XMZ/USDT opens on Xendris");
    [["d", "days"], ["h", "hours"], ["m", "min"], ["s", "sec"]].forEach(function (c) {
      var cell = el("span"), b = el("b", "00"); cell.appendChild(b); cell.appendChild(document.createTextNode(c[1])); clock.appendChild(cell);
      cells[c[0]] = b; if (c[0] === "d") cells.dayCell = cell;
    });
    link.href = URL_; link.rel = "noopener noreferrer";
    text.appendChild(title); text.appendChild(note);
    box.replaceChildren(text, clock, link);
    return { box: box, title: title, note: note, clock: clock, cells: cells };
  });
  function two(n) { return (n < 10 ? "0" : "") + n; }
  function set(n, t) { if (n.textContent !== t) n.textContent = t; }
  function tick() {
    var now = Date.now(), left = Math.max(0, Math.ceil((OPENS - now) / 1000)), days = Math.floor(left / 86400);
    views.forEach(function (v) {
      v.box.hidden = now >= HIDE;
      set(v.title, left ? "XMZ/USDT opens on Xendris" : "XMZ/USDT on Xendris: opening time reached");
      set(v.note, left ? "28 December 2026, 18:00 UTC" : "Check on the Xendris market page that trading has started.");
      v.clock.hidden = !left; v.clock.style.display = left ? "" : "none";
      v.cells.dayCell.style.display = days ? "" : "none";
      set(v.cells.d, two(days)); set(v.cells.h, two(Math.floor(left % 86400 / 3600)));
      set(v.cells.m, two(Math.floor(left % 3600 / 60))); set(v.cells.s, two(left % 60));
    });
    if (now < HIDE) setTimeout(tick, left ? 1000 - now % 1000 : 60000);
  }
  tick();
})();
