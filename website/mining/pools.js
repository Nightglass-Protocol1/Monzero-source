// Mining page: the Monzero pools that are running, their figures added up, and one XMRig command
// that names them all (XMRig mines on the first that answers). From /api/v1/mining/official-pools/,
// which reads each pool's own figures once a minute. When that cannot be read the page stays as written.
(function () {
  "use strict";
  var box = document.getElementById("pool-choice");
  if (!box || !window.fetch) return;
  function el(tag, text, cls) { var e = document.createElement(tag); if (text) e.textContent = text; if (cls) e.className = cls; return e; }
  function rate(h) { return h >= 1e6 ? (h / 1e6).toFixed(2) + " MH/s" : h >= 1e3 ? (h / 1e3).toFixed(1) + " kH/s" : Math.round(h) + " H/s"; }
  function count(n, one, many) { return n.toLocaleString("en-GB") + " " + (n === 1 ? one : many); }
  function command(pools, kind) {
    return ["xmrig -a rx/0"].concat(pools.map(function (p) {
      var port = p.ports && p.ports[kind] && p.ports[kind][0] ? p.ports[kind][0] : (kind === "solo" ? 4444 : 3333);
      return "-o " + p.host + ":" + port + " -u YOUR_MONZERO_ADDRESS -p rig1";
    })).join(" ");
  }
  function show(data) {
    var pools = data && Array.isArray(data.pools) ? data.pools.filter(function (p) { return p && /^pool[0-9]{0,2}\.monzero\.org$/.test(p.host); }) : [];
    var all = data && data.combined;
    if (!all || !all.online) return;
    box.textContent = "";
    var totals = el("dl", "", "pool-totals");
    [["Hashrate", rate(all.hashrate)], ["Miners", all.miners.toLocaleString("en-GB")], ["Workers", all.workers.toLocaleString("en-GB")],
     ["Blocks found", all.blocks_found.toLocaleString("en-GB")]].forEach(function (row) {
      var d = el("div"); d.appendChild(el("dt", row[0])); d.appendChild(el("dd", row[1])); totals.appendChild(d);
    });
    if (pools.length > 1) box.appendChild(el("p", "Monzero runs " + pools.length + " pools on separate servers. All together" + (all.complete ? "" : " (those answering right now)") + ":"));
    box.appendChild(totals);
    var list = el("ul", "", "pool-list");
    pools.forEach(function (p) {
      var li = el("li"), a = el("a", p.host);
      a.href = "https://" + p.host + "/";
      li.appendChild(el("strong", p.name + " · "));
      li.appendChild(a);
      li.appendChild(el("span", !p.online ? "Not answering right now" :
        rate(p.hashrate || 0) + " · " + count(p.miners || 0, "miner", "miners") + " · " + count(p.blocks_found || 0, "block found", "blocks found") +
        (p.payments_enabled ? "" : " · new: payouts are not switched on yet; what you mine is counted and paid once they are")));
      list.appendChild(li);
    });
    box.appendChild(list);
    // Only pools known to pay go into the command. The first pool stays in it when it is down
    var paying = pools.filter(function (p) { return p.online && p.payments_enabled; })
      .concat(pools.filter(function (p) { return !p.online && p.host === "pool.monzero.org"; }));
    if (paying.length > 1) {
      box.appendChild(el("p", "Name them all and your rig keeps earning when one is down: XMRig mines on the first that answers. Each pool counts and pays what is mined on it."));
      [["Pool mining, with the others as backups:", "shared"], ["Solo mining, the same way:", "solo"]].forEach(function (c) {
        box.appendChild(el("p", c[0])); var line = el("p"); line.appendChild(el("code", command(paying, c[1]))); box.appendChild(line);
      });
    }
    box.hidden = false;
  }
  function load() {
    fetch("/api/v1/mining/official-pools/", { credentials: "omit" }).then(function (r) { return r.ok ? r.json() : null; })
      .then(function (reply) { show(reply && reply.data); }).catch(function () {});
  }
  load();
  setInterval(function () { if (!document.hidden) load(); }, 60000);
})();
