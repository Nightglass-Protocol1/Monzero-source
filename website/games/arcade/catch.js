/* Coin Catch: catch falling XMZ in your wallet and keep clear of the trackers. */
(function () {
  "use strict";
  var A = window.MZArcade;
  if (!A) return;
  var W = A.W, H = A.H, C = A.C, TAU = A.TAU, PY = H - 78, PW = 92, s;

  function mult() { return 1 + Math.min(4, Math.floor(s.streak / 8)); }

  function spawn(g) {
    var r = Math.random(), bad = Math.min(0.36, 0.14 + s.t * 0.002), kind;
    if (s.rain > 0) kind = r < 0.22 ? "gold" : "coin";
    else if (r < bad) kind = "spy";
    else if (r < bad + 0.07) kind = "gold";
    else if (r < bad + 0.088) kind = "shield";
    else if (r < bad + 0.106) kind = "magnet";
    else if (r < bad + 0.116 && s.lives < 3) kind = "heart";
    else kind = "coin";
    var speed = Math.min(470, 190 + s.t * 2.3) * g.rand(0.85, 1.15) * (kind === "gold" ? 1.2 : 1);
    s.items.push({ k: kind, x: g.rand(28, W - 28), y: -24, vy: speed, r: kind === "spy" ? 17 : 15, rot: g.rand(0, TAU), free: s.rain > 0 });
  }

  function hurt(g) {
    if (s.shield) {
      s.shield = false; s.inv = 0.8;
      g.burst(s.x, PY - 14, C.mint, 18, { speed: 240 }); g.float("Shield used", s.x, PY - 40, C.mint);
      g.tone(520, 0.2, { type: "triangle", slide: 260, vol: 0.08 });
      return;
    }
    s.lives--; s.streak = 0; s.inv = 1.2;
    g.shake(10); g.burst(s.x, PY, C.danger, 22, { speed: 260 }); g.float("Tracked!", s.x, PY - 40, C.danger, 17);
    g.noise(0.25, 0.1); g.tone(150, 0.35, { type: "sawtooth", slide: 60, vol: 0.07 });
    if (s.lives <= 0) g.over(s.caught + " coins caught · best streak " + s.bestStreak);
  }

  function collect(g, it) {
    var m = mult();
    if (it.k === "coin" || it.k === "gold") {
      var pts = (it.k === "gold" ? 50 : 10) * m;
      s.streak++; s.caught++; s.bestStreak = Math.max(s.bestStreak, s.streak);
      g.add(pts);
      g.float("+" + pts, it.x, PY - 26, it.k === "gold" ? C.gold : C.mint, it.k === "gold" ? 18 : 14);
      g.burst(it.x, PY - 10, it.k === "gold" ? C.gold : C.accent, it.k === "gold" ? 14 : 6, { speed: 170, life: 0.45, up: 90 });
      g.tone(it.k === "gold" ? 880 : 520 + (s.streak % 8) * 45, 0.08, { type: "triangle", vol: 0.07 });
      if (it.k === "gold") g.tone(1320, 0.14, { type: "triangle", vol: 0.05, delay: 0.06 });
      if (mult() > m) { g.float("×" + mult() + " multiplier!", W / 2, 150, C.gold, 20); g.tone(659, 0.1, { type: "square", vol: 0.04, delay: 0.05 }); g.tone(988, 0.16, { type: "square", vol: 0.04, delay: 0.14 }); }
    } else if (it.k === "spy") {
      if (s.inv <= 0) hurt(g);
    } else {
      if (it.k === "shield") { s.shield = true; g.float("Privacy shield", it.x, PY - 30, C.mint, 16); }
      else if (it.k === "magnet") { s.magnet = 7; g.float("Coin magnet", it.x, PY - 30, C.violet, 16); }
      else { s.lives = Math.min(3, s.lives + 1); g.float("+1 life", it.x, PY - 30, "#ff9db0", 16); }
      g.burst(it.x, PY - 10, C.ink, 12, { speed: 200 });
      g.tone(440, 0.1, { type: "triangle", vol: 0.07 }); g.tone(660, 0.1, { type: "triangle", vol: 0.07, delay: 0.09 }); g.tone(880, 0.18, { type: "triangle", vol: 0.07, delay: 0.18 });
    }
  }

  function drawItem(g, ctx, it) {
    var x = it.x, y = it.y, i;
    if (it.k === "coin") { g.coin(x, y, 15); return; }
    if (it.k === "gold") {                    // a gold block
      ctx.save(); ctx.translate(x, y); ctx.rotate(it.rot);
      ctx.shadowColor = C.gold; ctx.shadowBlur = 14;
      g.rr(-14, -14, 28, 28, 6); ctx.fillStyle = C.gold; ctx.fill();
      ctx.shadowBlur = 0;
      g.rr(-8, -8, 16, 16, 3); ctx.fillStyle = "#b8862b"; ctx.fill();
      ctx.fillStyle = "rgba(255,255,255,0.55)"; ctx.fillRect(-11, -11, 14, 2.5);
      ctx.restore(); return;
    }
    if (it.k === "spy") {                     // a spiky red eye that watches the wallet
      ctx.fillStyle = C.danger; ctx.beginPath();
      for (i = 0; i < 16; i++) { var a = it.rot + i * TAU / 16, rr = i % 2 ? 13 : 19; ctx.lineTo(x + Math.cos(a) * rr, y + Math.sin(a) * rr); }
      ctx.closePath(); ctx.fill();
      ctx.fillStyle = "#fff"; ctx.beginPath(); ctx.ellipse(x, y, 9, 6.5, 0, 0, TAU); ctx.fill();
      var d = Math.atan2(PY - y, s.x - x);
      ctx.fillStyle = "#200"; ctx.beginPath(); ctx.arc(x + Math.cos(d) * 3.5, y + Math.sin(d) * 2.5, 3.6, 0, TAU); ctx.fill();
      return;
    }
    var col = it.k === "shield" ? C.mint : it.k === "magnet" ? C.violet : "#ff9db0";
    ctx.shadowColor = col; ctx.shadowBlur = 12;
    ctx.fillStyle = C.panel; ctx.beginPath(); ctx.arc(x, y, 15, 0, TAU); ctx.fill();
    ctx.shadowBlur = 0;
    ctx.strokeStyle = col; ctx.lineWidth = 2.5; ctx.stroke();
    if (it.k === "shield") {
      ctx.fillStyle = col; ctx.beginPath(); ctx.moveTo(x, y - 8); ctx.lineTo(x + 7, y - 5); ctx.lineTo(x + 6, y + 3); ctx.lineTo(x, y + 9); ctx.lineTo(x - 6, y + 3); ctx.lineTo(x - 7, y - 5); ctx.closePath(); ctx.fill();
    } else if (it.k === "magnet") {
      ctx.strokeStyle = col; ctx.lineWidth = 4.5; ctx.lineCap = "butt"; ctx.beginPath(); ctx.arc(x, y + 1, 5.5, 0, Math.PI); ctx.moveTo(x - 5.5, y + 1); ctx.lineTo(x - 5.5, y - 7); ctx.moveTo(x + 5.5, y + 1); ctx.lineTo(x + 5.5, y - 7); ctx.stroke();
    } else g.text("♥", x, y + 6, 17, col, "center", 700);
  }

  A.run({
    peek: function () { return s; },   // for the automated tests
    id: "catch", title: "Coin Catch", tagline: "Fill your wallet, stay private",
    help: ["Move your wallet to catch falling XMZ.", "Mouse, finger, or the arrow keys.", "Keep clear of the red trackers.", "A catch streak multiplies your score up to ×5."],
    init: function (g) {
      s = { x: W / 2, lives: 3, streak: 0, bestStreak: 0, caught: 0, t: 0, next: 0.6, items: [], inv: 0, shield: false, magnet: 0, rain: 0, rainIn: 26, found: 0, banner: 0 };
    },
    update: function (g, dt) {
      var inp = g.input, i, it;
      s.t += dt; s.inv = Math.max(0, s.inv - dt); s.magnet = Math.max(0, s.magnet - dt); s.banner = Math.max(0, s.banner - dt);
      if (inp.left || inp.right) s.x += ((inp.right ? 1 : 0) - (inp.left ? 1 : 0)) * 580 * dt;
      else if (inp.source === "pointer" && inp.pseen && (inp.ptype === "mouse" || inp.pdown)) s.x += (inp.px - s.x) * Math.min(1, dt * 24);
      s.x = g.clamp(s.x, PW / 2, W - PW / 2);

      if (s.rain > 0) s.rain -= dt;
      else if ((s.rainIn -= dt) <= 0) {       // a block is found: a few seconds of nothing but coins
        s.rain = 4.5; s.rainIn = 30; s.found++; s.banner = 2.2;
        for (i = s.items.length - 1; i >= 0; i--) if (s.items[i].k === "spy") { g.burst(s.items[i].x, s.items[i].y, C.danger, 8); s.items.splice(i, 1); }
        g.tone(523, 0.1, { type: "triangle", vol: 0.08 }); g.tone(659, 0.1, { type: "triangle", vol: 0.08, delay: 0.1 }); g.tone(784, 0.1, { type: "triangle", vol: 0.08, delay: 0.2 }); g.tone(1047, 0.3, { type: "triangle", vol: 0.08, delay: 0.3 });
      }
      if ((s.next -= dt) <= 0) { spawn(g); s.next = Math.max(0.24, 0.62 - s.t * 0.0036) * g.rand(0.7, 1.3) * (s.rain > 0 ? 0.3 : 1); }

      for (i = s.items.length - 1; i >= 0; i--) {
        it = s.items[i];
        it.y += it.vy * dt; it.rot += dt * (it.k === "spy" ? 1.5 : 2.4);
        if (s.magnet > 0 && (it.k === "coin" || it.k === "gold") && it.y > 90) it.x += (s.x - it.x) * Math.min(1, dt * 3.4);
        if (it.y + it.r >= PY - 12 && it.y - it.r <= PY + 14 && Math.abs(it.x - s.x) <= PW / 2 + it.r * 0.55) {
          s.items.splice(i, 1); collect(g, it);
          if (s.lives <= 0) return;
        } else if (it.y - it.r > H) {
          s.items.splice(i, 1);
          if ((it.k === "coin" || it.k === "gold") && !it.free && s.streak >= 8) { g.float("Streak lost", it.x, H - 30, C.muted, 13); g.tone(200, 0.12, { type: "triangle", vol: 0.05 }); }
          if ((it.k === "coin" || it.k === "gold") && !it.free) s.streak = 0;
        }
      }
    },
    draw: function (g, ctx) {
      var i, x = s.x, blink = s.inv > 0 && Math.floor(g.time * 14) % 2 === 0;
      g.bg(s.rain > 0 ? "#06181a" : null, s.rain > 0 ? "#0d2f2c" : null);
      ctx.fillStyle = C.line; ctx.fillRect(0, PY + 30, W, 2);
      ctx.fillStyle = "#06181e"; ctx.fillRect(0, PY + 32, W, H - PY - 32);
      for (i = 0; i < s.items.length; i++) drawItem(g, ctx, s.items[i]);
      // the wallet
      if (s.magnet > 0) {
        ctx.strokeStyle = "rgba(180,140,255," + (0.25 + 0.2 * Math.sin(g.time * 9)) + ")"; ctx.lineWidth = 2;
        ctx.beginPath(); ctx.arc(x, PY + 6, 62 + 5 * Math.sin(g.time * 6), Math.PI, TAU); ctx.stroke();
      }
      if (!blink) {
        ctx.shadowColor = C.accent; ctx.shadowBlur = 16;
        g.rr(x - PW / 2, PY - 8, PW, 36, 9); ctx.fillStyle = C.panel; ctx.fill();
        ctx.shadowBlur = 0;
        ctx.strokeStyle = C.accent; ctx.lineWidth = 2.5; ctx.stroke();
        g.rr(x - PW / 2 + 9, PY - 3, PW - 18, 6, 3); ctx.fillStyle = "#02080b"; ctx.fill();
        g.coin(x, PY + 15, 9);
      }
      if (s.shield) {
        ctx.strokeStyle = C.mint; ctx.lineWidth = 3; ctx.shadowColor = C.mint; ctx.shadowBlur = 12;
        ctx.beginPath(); ctx.arc(x, PY + 10, 58, Math.PI * 1.12, Math.PI * 1.88); ctx.stroke(); ctx.shadowBlur = 0;
      }
      if (s.banner > 0) {
        ctx.globalAlpha = Math.min(1, s.banner * 2);
        g.text("BLOCK FOUND!", W / 2, 210, 30, C.gold, "center", 700);
        g.text(g.height ? "Block #" + g.fmt(g.height + s.found) + " · coin shower" : "Coin shower", W / 2, 238, 15, C.mint, "center", 600);
        ctx.globalAlpha = 1;
      }
    },
    hud: function (g) {
      var m = mult();
      g.hearts(s.lives);
      if (m > 1) g.text("×" + m + " multiplier", W / 2, 52, 14, C.gold, "center", 700);
      else g.text("streak " + s.streak + " / 8", W / 2, 50, 12, C.muted, "center", 600);
    }
  });
})();
