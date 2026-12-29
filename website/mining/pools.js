// Mining page: when Monzero runs more than one pool, show them all with whether each answers,
// and one XMRig command that names them all (XMRig mines on the first that answers). The pools
// come from /api/v1/mining/official-pools/, which reads each pool's own figures once a minute.
// With one pool, or when the list cannot be read, the page stays as it is written.
(function () {
  "use strict";
  var box = document.getElementById("pool-choice");
  if (!box || !window.fetch) return;
  function el(tag, text, cls) { var e = document.createElement(tag); if (text) e.textContent = text; if (cls) e.className = cls; return e; }
  function rate(h) { return h >= 1e6 ? (h / 1e6).toFixed(2) + " MH/s" : h >= 1e3 ? (h / 1e3).toFixed(2) + " kH/s" : Math.round(h) + " H/s"; }
  function command(pools, kind) {
    var parts = ["xmrig -a rx/0"];
    pools.forEach(function (p) {
      var port = p.online && p.ports && p.ports[kind] && p.ports[kind][0] ? p.ports[kind][0] : (kind === "solo" ? 4444 : 3333);
      parts.push("-o " + p.host + ":" + port + " -u YOUR_MONZERO_ADDRESS -p rig1");
    });
    return parts.join(" ");
  }
  fetch("/api/v1/mining/official-pools/", { credentials: "omit" }).then(function (r) { return r.ok ? r.json() : null; }).then(function (reply) {
    var pools = reply && reply.data && Array.isArray(reply.data.pools) ? reply.data.pools : (reply && Array.isArray(reply.pools) ? reply.pools : []);
    pools = pools.filter(function (p) { return p && /^pool[0-9]{0,2}\.monzero\.org$/.test(p.host); });
    if (pools.length < 2) return;
    // Pools that answer first, so the command starts with one that works right now
    var order = pools.filter(function (p) { return p.online; }).concat(pools.filter(function (p) { return !p.online; }));
    box.textContent = "";
    box.appendChild(el("h3", "More than one pool"));
    box.appendChild(el("p", "Monzero runs " + pools.length + " pools on separate servers, with the same rules. Each pool counts and pays what is mined on it. Name them all and your rig keeps earning when one is down: XMRig mines on the first pool that answers and moves on when it stops answering."));
    var list = el("ul");
    pools.forEach(function (p) {
      var li = el("li"), a = el("a", p.host);
      a.href = "https://" + p.host + "/";
      li.appendChild(el("strong", p.name + ": "));
      li.appendChild(a);
      li.appendChild(document.createTextNode(p.online
        ? " · answering · " + p.miners + (p.miners === 1 ? " miner" : " miners") + " · " + rate(p.hashrate || 0) + (p.payments_enabled ? "" : " · payouts not switched on yet")
        : " · not answering right now"));
      list.appendChild(li);
    });
    box.appendChild(list);
    box.appendChild(el("p", "Pool mining, with the others as backups:"));
    var shared = el("p"); shared.appendChild(el("code", command(order, "shared"))); box.appendChild(shared);
    box.appendChild(el("p", "Solo mining, the same way:"));
    var solo = el("p"); solo.appendChild(el("code", command(order, "solo"))); box.appendChild(solo);
    box.appendChild(el("p", "To see what you have earned, open the page of the pool you mined on."));
    box.hidden = false;
  }).catch(function () {});
})();
