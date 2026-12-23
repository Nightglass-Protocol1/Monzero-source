// Keeps the two facts that change most often current without an edit to the page: the desktop
// version, and whether each market takes new trades (the project's signed control documents).
// The written text stays as it is when a request fails. Display only: wallets check the signature.
(function () {
  "use strict";
  function json(url) {
    return fetch(url, { cache: "no-store" }).then(function (r) { return r.ok ? r.json() : null; }).catch(function () { return null; });
  }

  json("/releases/latest.json").then(function (d) {
    if (!d || !/^\d+\.\d+\.\d+$/.test(d.version)) return;
    document.querySelectorAll("[data-latest-version]").forEach(function (el) { el.textContent = "v" + d.version; });
  });

  var tags = Array.prototype.slice.call(document.querySelectorAll("[data-control]"));
  var names = tags.map(function (t) { return t.dataset.control; }).filter(function (n, i, all) { return all.indexOf(n) === i; });
  Promise.all(names.map(function (name) {
    return json("/dex/control/" + name + ".json").then(function (d) {
      var p;
      try { p = JSON.parse(d.payload); } catch (e) { return null; }
      if (!p || p.network !== name || typeof p.newTradesEnabled !== "boolean" || typeof p.expiresAt !== "number") return null;
      var open = p.newTradesEnabled && p.expiresAt * 1000 > Date.now();
      tags.forEach(function (t) {
        if (t.dataset.control !== name) return;
        t.dataset.state = open ? "live" : "paused";
        t.textContent = open ? "Open" : "Paused";
      });
      return { name: name, open: open };
    });
  })).then(function (all) {
    var known = all.filter(Boolean);
    if (known.length === names.length) document.getElementById("market-check").hidden = false;
    var sol = known.filter(function (m) { return m.name.indexOf("sol-") === 0; });
    // The note explains the Solana pause; it goes once every Solana market is open again.
    if (sol.length === 2 && sol.every(function (m) { return m.open; })) document.getElementById("sol-paused").hidden = true;
  });
})();
