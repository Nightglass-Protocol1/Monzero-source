/* Hash Hunt: twelve hashes, one winner. Pick the hash with the most zeros at the front before the timer runs out. */
(function () {
  "use strict";
  var A = window.MZArcade;
  if (!A) return;
  var W = A.W, H = A.H, C = A.C, COLS = 3, ROWS = 4, TW = 136, TH = 92, GAP = 10, GX = (W - COLS * TW - (COLS - 1) * GAP) / 2, GY = 156;
  var HEX = "0123456789abcdef", MONO = 'ui-monospace, "SFMono-Regular", Menlo, Consolas, "Liberation Mono", monospace', s;

  function mult() { return 1 + Math.min(4, Math.floor(s.streak / 4)); }
  function hash(g, zeros) {
    var out = "", i;
    for (i = 0; i < zeros; i++) out += "0";
    if (out.length < 6) out += HEX[1 + ((Math.random() * 15) | 0)];
    while (out.length < 6) out += HEX[(Math.random() * 16) | 0];
    return out;
  }
  function board(g) {
    var k = 1 + Math.min(3, Math.floor(s.level / 4)), near = Math.min(0.7, 0.25 + s.level * 0.03), i;
    s.win = (Math.random() * COLS * ROWS) | 0; s.need = k; s.tiles = [];
    for (i = 0; i < COLS * ROWS; i++) {
      var z = i === s.win ? k : Math.random() < near ? k - 1 : (Math.random() * k) | 0;
      s.tiles.push({ h: hash(g, z), t: -i * 0.022, state: "" });
    }
    s.max = Math.max(2.1, 5.6 - s.level * 0.2); s.left = s.max; s.phase = "play";
  }
  function fail(g, i, why) {
    s.lives--; s.streak = 0; s.phase = "reveal"; s.wait = 1.1;
    if (i != null) s.tiles[i].state = "wrong";
    s.tiles[s.win].state = "answer";
    g.shake(9); g.noise(0.2, 0.09); g.tone(160, 0.3, { type: "sawtooth", slide: 70, vol: 0.06 });
    g.float(why, W / 2, 128, C.danger, 16);
  }
  function choose(g, i) {
    if (s.phase !== "play" || i < 0 || i >= s.tiles.length) return;
    if (i !== s.win) { fail(g, i, "Not that one"); return; }
    var m = mult(), pts = (10 + Math.ceil(20 * s.left / s.max)) * m, cx = GX + (i % COLS) * (TW + GAP) + TW / 2, cy = GY + Math.floor(i / COLS) * (TH + GAP) + TH / 2;
    s.streak++; s.found++; s.tiles[i].state = "right"; s.phase = "reveal"; s.wait = 0.34;
    g.add(pts); g.float("+" + pts, cx, cy - 30, C.gold, 20);
    g.burst(cx, cy, C.gold, 16, { speed: 240, life: 0.5 }); g.burst(cx, cy, C.mint, 10, { speed: 160, life: 0.5 });
    var f = 440 * Math.pow(1.0595, Math.min(s.streak, 12));
    g.tone(f, 0.09, { type: "triangle", vol: 0.08 }); g.tone(f * 1.5, 0.16, { type: "triangle", vol: 0.06, delay: 0.07 });
    if (mult() > m) g.float("×" + mult() + " multiplier!", W / 2, 128, C.gold, 18);
  }

  A.run({
    peek: function () { return s; },   // for the automated tests
    id: "hunt", title: "Hash Hunt", tagline: "Find the winning hash", overTitle: "Out of time",
    help: ["Mining is a hunt for a hash that starts with zeros.", "Tap the hash with the MOST zeros at the front.", "Be quick: faster picks score more.", "Keys: arrows to move, Space to pick."],
    init: function (g) {
      s = { level: 0, lives: 3, streak: 0, found: 0, cursor: 4, prev: {}, tiles: [], phase: "play", wait: 0 };
      board(g);
    },
    action: function (g, x, y) {
      if (x == null) { choose(g, s.cursor); return; }
      var cx = Math.floor((x - GX) / (TW + GAP)), cy = Math.floor((y - GY) / (TH + GAP));
      if (cx < 0 || cx >= COLS || cy < 0 || cy >= ROWS) return;
      if (x - GX - cx * (TW + GAP) > TW || y - GY - cy * (TH + GAP) > TH) return;     // in the gap between tiles
      s.cursor = cy * COLS + cx; choose(g, s.cursor);
    },
    update: function (g, dt) {
      var inp = g.input, p = s.prev, i;
      if (inp.left && !p.left && s.cursor % COLS > 0) s.cursor--;
      if (inp.right && !p.right && s.cursor % COLS < COLS - 1) s.cursor++;
      if (inp.up && !p.up && s.cursor >= COLS) s.cursor -= COLS;
      if (inp.down && !p.down && s.cursor < COLS * (ROWS - 1)) s.cursor += COLS;
      s.prev = { left: inp.left, right: inp.right, up: inp.up, down: inp.down };
      for (i = 0; i < s.tiles.length; i++) s.tiles[i].t += dt;
      if (s.phase === "play") {
        s.left -= dt;
        if (s.left <= 0) { s.left = 0; fail(g, null, "Too slow"); }
      } else if ((s.wait -= dt) <= 0) {
        if (s.lives <= 0) { g.over(s.found + " blocks found · reached level " + (s.level + 1)); return; }
        s.level++; board(g);
        if (s.level % 4 === 0 && s.level <= 12) { g.float("Harder: look for " + s.need + " zeros", W / 2, 128, C.accent, 17); g.tone(659, 0.1, { type: "square", vol: 0.04 }); g.tone(880, 0.16, { type: "square", vol: 0.04, delay: 0.1 }); }
      }
    },
    draw: function (g, ctx) {
      var i, t, x, y, frac = s.left / s.max, keys = g.input.source === "keys";
      g.bg();
      g.text("Most zeros at the front wins", W / 2, 88, 16, C.ink, "center", 600);
      g.rr(GX, 104, W - GX * 2, 8, 4); ctx.fillStyle = "rgba(255,255,255,0.1)"; ctx.fill();
      g.rr(GX, 104, (W - GX * 2) * Math.max(0, frac), 8, 4); ctx.fillStyle = frac < 0.3 ? C.danger : frac < 0.6 ? C.gold : C.accent; ctx.fill();
      for (i = 0; i < s.tiles.length; i++) {
        t = s.tiles[i]; x = GX + (i % COLS) * (TW + GAP); y = GY + Math.floor(i / COLS) * (TH + GAP);
        var pop = g.clamp(t.t / 0.14, 0, 1), dim = s.phase === "reveal" && !t.state;
        if (pop <= 0) continue;
        ctx.save();
        ctx.translate(x + TW / 2, y + TH / 2); ctx.scale(0.86 + 0.14 * pop, 0.86 + 0.14 * pop); ctx.globalAlpha = pop * (dim ? 0.35 : 1);
        g.rr(-TW / 2, -TH / 2, TW, TH, 12);
        ctx.fillStyle = t.state === "right" || t.state === "answer" ? "rgba(255,209,102,0.16)" : t.state === "wrong" ? "rgba(255,93,115,0.2)" : C.panel; ctx.fill();
        ctx.lineWidth = t.state ? 3 : 1.5;
        ctx.strokeStyle = t.state === "right" || t.state === "answer" ? C.gold : t.state === "wrong" ? C.danger : C.line; ctx.stroke();
        if (keys && i === s.cursor && s.phase === "play") { g.rr(-TW / 2 - 4, -TH / 2 - 4, TW + 8, TH + 8, 15); ctx.strokeStyle = C.accent; ctx.lineWidth = 2.5; ctx.stroke(); }
        ctx.font = "600 25px " + MONO; ctx.textAlign = "left"; ctx.textBaseline = "middle";
        var w = ctx.measureText(t.h).width, z = 0, show = t.state === "right" || t.state === "answer";
        while (show && t.h[z] === "0") z++;
        var head = t.h.slice(0, z), hw = ctx.measureText(head).width;
        ctx.fillStyle = C.gold; ctx.fillText(head, -w / 2, 1);
        ctx.fillStyle = t.state === "wrong" ? C.danger : C.ink; ctx.fillText(t.h.slice(z), -w / 2 + hw, 1);
        ctx.restore();
      }
      var by = GY + ROWS * (TH + GAP) + 26;
      g.text("BLOCKS FOUND", GX, by, 10, C.muted, "left", 600); g.text(g.fmt(s.found), GX, by + 26, 22, C.ink, "left", 700);
      g.text("MULTIPLIER", W - GX, by, 10, C.muted, "right", 600); g.text("×" + mult(), W - GX, by + 26, 22, mult() > 1 ? C.gold : C.ink, "right", 700);
      g.text(g.height ? "Next block: #" + g.fmt(g.height + s.found + 1) : "Streak: " + s.streak, W / 2, by + 22, 13, C.mint, "center", 600);
    },
    hud: function (g) {
      g.hearts(s.lives);
      g.text("LEVEL " + (s.level + 1), W / 2, 50, 12, C.muted, "center", 600);
    }
  });
})();
