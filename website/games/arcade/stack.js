/* Chain Stack: drop each sliding block onto the chain. Whatever overhangs is cut off. */
(function () {
  "use strict";
  var A = window.MZArcade;
  if (!A) return;
  var W = A.W, H = A.H, C = A.C, BH = 34, BASE_Y = H - 110, START_W = 230, s;

  function shade(i, light) { return "hsl(" + Math.round(176 + 24 * Math.sin(i * 0.31)) + ",70%," + light + "%)"; }
  function levelY(i) { return BASE_Y - i * BH; }
  function label(g, i) { return "#" + g.fmt((s.base || 0) + i); }

  function spawn() {
    var top = s.blocks[s.blocks.length - 1], n = s.blocks.length, fromLeft = n % 2 === 1;
    s.cur = { w: top.w, x: fromLeft ? -top.w * 0.7 : W - top.w * 0.3, dir: fromLeft ? 1 : -1, speed: Math.min(560, 170 + n * 6.5) };
  }

  function drop(g) {
    var c = s.cur, top = s.blocks[s.blocks.length - 1], n = s.blocks.length, y = levelY(n) + s.cam;
    var left = Math.max(c.x, top.x), right = Math.min(c.x + c.w, top.x + top.w), overlap = right - left, block;
    if (overlap <= 2) {                       // missed the chain completely
      s.debris.push({ x: c.x, y: levelY(n), w: c.w, i: n, vx: c.dir * 70, vy: 0, rot: 0, vr: c.dir * 1.4 });
      s.cur = null; s.dead = 0.9;
      g.shake(9); g.noise(0.3, 0.1); g.tone(170, 0.5, { type: "sawtooth", slide: 45, vol: 0.06 });
      return;
    }
    if (Math.abs(c.x - top.x) <= 6) {         // perfect: keeps its width, and a streak wins some back
      s.combo++; s.perfects++;
      var grow = s.combo >= 3 ? Math.max(0, Math.min(14, START_W - top.w)) : 0;
      block = { x: g.clamp(top.x - grow / 2, 0, W - top.w - grow), w: top.w + grow, t: 0, perfect: true };
      g.add(1 + Math.min(s.combo, 5));
      g.float(s.combo > 1 ? "PERFECT ×" + s.combo : "PERFECT", block.x + block.w / 2, y - 12, C.gold, 17);
      g.burst(block.x, y + BH / 2, C.mint, 7, { speed: 170, life: 0.5 });
      g.burst(block.x + block.w, y + BH / 2, C.mint, 7, { speed: 170, life: 0.5 });
      var f = 392 * Math.pow(1.0595, Math.min(s.combo - 1, 9) * 2);
      g.tone(f, 0.18, { type: "triangle", vol: 0.09 }); g.tone(f * 1.5, 0.22, { type: "triangle", vol: 0.05, delay: 0.05 });
    } else {
      s.combo = 0;
      var cutLeft = c.x < top.x;
      block = { x: left, w: overlap, t: 0 };
      s.debris.push({ x: cutLeft ? c.x : right, y: levelY(n), w: c.w - overlap, i: n, vx: cutLeft ? -55 : 55, vy: 0, rot: 0, vr: cutLeft ? -1.6 : 1.6 });
      g.add(1);
      g.tone(196, 0.09, { type: "square", vol: 0.045 }); g.noise(0.05, 0.035);
    }
    s.blocks.push(block);
    if (n % 10 === 0) {
      g.float(n + " blocks high!", W / 2, 170, C.accent, 22);
      g.tone(659, 0.1, { type: "triangle", vol: 0.07, delay: 0.1 }); g.tone(880, 0.18, { type: "triangle", vol: 0.07, delay: 0.2 });
    }
    spawn();
  }

  function drawBlock(g, ctx, x, y, w, i, age, moving) {
    if (w <= 0) return;
    var grad = ctx.createLinearGradient(0, y, 0, y + BH - 3);
    grad.addColorStop(0, shade(i, moving ? 62 : 54)); grad.addColorStop(1, shade(i, moving ? 46 : 36));
    if (moving) { ctx.shadowColor = C.accent; ctx.shadowBlur = 16; }
    g.rr(x, y, w, BH - 3, 5); ctx.fillStyle = grad; ctx.fill();
    ctx.shadowBlur = 0;
    ctx.fillStyle = "rgba(255,255,255,0.2)"; ctx.fillRect(x + 3, y + 2, Math.max(0, w - 6), 2);
    if (age < 0.28) { ctx.globalAlpha = (1 - age / 0.28) * 0.55; g.rr(x, y, w, BH - 3, 5); ctx.fillStyle = "#ffffff"; ctx.fill(); ctx.globalAlpha = 1; }
    if (w > 74) g.text(label(g, i), x + w / 2, y + 21, 12, "rgba(2,24,28,0.8)", "center", 700);
  }

  A.run({
    peek: function () { return s; },   // for the automated tests
    id: "stack", title: "Chain Stack", tagline: "Build the tallest chain you can",
    help: ["A block slides across the top of the chain.", "Tap, click or press Space to drop it.", "Anything hanging over the edge is cut off.", "Land it exactly to keep its full width."],
    init: function (g) {
      s = { blocks: [{ x: (W - START_W) / 2, w: START_W, t: 9 }], debris: [], combo: 0, perfects: 0, cam: 0, dead: 0, base: g.height || 0 };
      spawn();
    },
    action: function (g) { if (!s.dead && s.cur) drop(g); },
    update: function (g, dt) {
      var c = s.cur, i;
      if (!s.base && g.height) s.base = g.height;   // the real chain height can arrive just after the first drop
      if (s.dead) {
        s.dead -= dt;
        if (s.dead <= 0) { s.dead = 0; g.over((s.blocks.length - 1) + " blocks stacked · " + s.perfects + " perfect"); }
      } else if (c) {
        c.x += c.dir * c.speed * dt;
        var lo = -c.w * 0.7, hi = W - c.w * 0.3;
        if (c.x < lo) { c.x = lo; c.dir = 1; } else if (c.x > hi) { c.x = hi; c.dir = -1; }
      }
      for (i = 0; i < s.blocks.length; i++) s.blocks[i].t += dt;
      for (i = s.debris.length - 1; i >= 0; i--) {
        var d = s.debris[i];
        d.vy += 1100 * dt; d.y += d.vy * dt; d.x += d.vx * dt; d.rot += d.vr * dt;
        if (d.y + s.cam > H + 80) s.debris.splice(i, 1);
      }
      var target = Math.max(0, (s.blocks.length - 9) * BH);
      s.cam += (target - s.cam) * Math.min(1, dt * 6);
    },
    draw: function (g, ctx) {
      g.bg();
      var n = s.blocks.length, first = Math.max(0, n - 24), i, b, top = s.blocks[n - 1];
      // the ground the chain stands on
      var ground = BASE_Y + BH + s.cam;
      if (ground < H + 4) {
        ctx.fillStyle = "#06181e"; ctx.fillRect(0, ground, W, H - ground);
        ctx.fillStyle = C.line; ctx.fillRect(0, ground, W, 2);
      }
      if (s.cur) {                              // faint guides up from the edges of the top block
        ctx.strokeStyle = "rgba(63,223,232,0.13)"; ctx.lineWidth = 1; ctx.setLineDash([4, 6]);
        ctx.beginPath();
        ctx.moveTo(top.x, levelY(n - 1) + s.cam); ctx.lineTo(top.x, levelY(n) + s.cam - 26);
        ctx.moveTo(top.x + top.w, levelY(n - 1) + s.cam); ctx.lineTo(top.x + top.w, levelY(n) + s.cam - 26);
        ctx.stroke(); ctx.setLineDash([]);
      }
      for (i = first; i < n; i++) { b = s.blocks[i]; drawBlock(g, ctx, b.x, levelY(i) + s.cam, b.w, i, b.t, false); }
      if (s.cur) drawBlock(g, ctx, s.cur.x, levelY(n) + s.cam, s.cur.w, n, 9, true);
      for (i = 0; i < s.debris.length; i++) {
        var d = s.debris[i];
        ctx.save(); ctx.translate(d.x + d.w / 2, d.y + s.cam + BH / 2); ctx.rotate(d.rot); ctx.globalAlpha = 0.85;
        drawBlock(g, ctx, -d.w / 2, -BH / 2, d.w, d.i, 9, false);
        ctx.restore(); ctx.globalAlpha = 1;
      }
    },
    hud: function (g) {
      g.text("NEXT BLOCK", W / 2, 17, 10, C.muted, "center", 600);
      g.text(label(g, s.blocks.length), W / 2, 40, 19, C.mint, "center", 700);
      if (s.combo > 1) g.text("streak ×" + s.combo, W / 2, 62, 13, C.gold, "center", 600);
    }
  });
})();
