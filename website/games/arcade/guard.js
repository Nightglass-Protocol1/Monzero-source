/* Node Guard: your node fires by itself. Steer it, clear each wave of junk traffic, beat the boss. */
(function () {
  "use strict";
  var A = window.MZArcade;
  if (!A) return;
  var W = A.W, H = A.H, C = A.C, TAU = A.TAU, PY = H - 74, ORANGE = "#ff9a4c", PINK = "#ff9db0", s;
  var KIND = {
    drone:   { hp: 1,  r: 14, pts: 10,  color: C.danger, drop: 0.06 },
    zig:     { hp: 2,  r: 15, pts: 20,  color: C.violet, drop: 0.08 },
    shooter: { hp: 3,  r: 17, pts: 40,  color: C.gold,   drop: 0.14 },
    tank:    { hp: 7,  r: 24, pts: 60,  color: ORANGE,   drop: 0.45 },
    boss:    { hp: 70, r: 46, pts: 500, color: C.danger, drop: 1 }
  };

  function buildWave(g) {
    var n = s.wave, q = [], i;
    if (n % 5 === 0) { q.push("boss"); for (i = 0; i < 4 + n / 5; i++) q.push("drone"); }
    else {
      var count = Math.min(30, 5 + n * 2), pool = ["drone", "drone", "drone"];
      if (n >= 2) pool.push("zig", "zig");
      if (n >= 3) pool.push("shooter");
      if (n >= 4) pool.push("tank");
      if (n >= 7) pool.push("zig", "shooter");
      for (i = 0; i < count; i++) q.push(g.pick(pool));
    }
    s.queue = q; s.spawnT = 0.4;
  }

  function addFoe(g, kind) {
    var k = KIND[kind], n = s.wave, f = { kind: kind, x: g.rand(30, W - 30), y: -k.r - 4, r: k.r, hp: k.hp, max: k.hp, t: g.rand(0, 6), hit: 0, fire: g.rand(0.8, 1.8) };
    if (kind === "drone") { f.vy = Math.min(175, 72 + n * 5) * g.rand(0.85, 1.15); f.vx = g.rand(-22, 22); }
    else if (kind === "zig") { f.vy = Math.min(150, 62 + n * 4); f.x0 = g.rand(90, W - 90); f.x = f.x0; }
    else if (kind === "shooter") { f.vy = 110; f.stop = g.rand(130, 270); f.stay = 9; f.vx = g.pick([-26, 26]); }
    else if (kind === "tank") { f.vy = Math.min(80, 38 + n * 2); f.hp = f.max = k.hp + Math.floor(n / 4) * 2; }
    else { f.x = W / 2; f.vy = 70; f.hp = f.max = k.hp + (n / 5 - 1) * 30; f.call = 5; }
    s.foes.push(f);
  }

  function hurt(g) {
    if (s.inv > 0) return;
    if (s.shield) {
      s.shield = false; s.inv = 1;
      g.burst(s.x, PY, C.mint, 20, { speed: 250, gravity: 0 }); g.float("Shield used", s.x, PY - 40, C.mint);
      g.tone(520, 0.2, { type: "triangle", slide: 260, vol: 0.08 });
      return;
    }
    s.lives--; s.inv = 1.7; s.weapon = Math.max(1, s.weapon - 1);
    g.shake(12); g.burst(s.x, PY, C.danger, 26, { speed: 280, gravity: 0 });
    g.noise(0.3, 0.12); g.tone(140, 0.4, { type: "sawtooth", slide: 50, vol: 0.07 });
    if (s.lives <= 0) { g.burst(s.x, PY, C.accent, 40, { speed: 340, gravity: 0, life: 1 }); g.over("Reached wave " + s.wave + " · " + s.kills + " packets cleared"); }
  }

  function kill(g, f, i) {
    var k = KIND[f.kind];
    s.foes.splice(i, 1); s.kills++;
    g.add(k.pts);
    g.burst(f.x, f.y, k.color, f.kind === "boss" ? 70 : 8 + f.r / 2, { speed: f.kind === "boss" ? 380 : 210, gravity: 0, life: f.kind === "boss" ? 1.1 : 0.55 });
    g.float("+" + k.pts, f.x, f.y - f.r, f.kind === "boss" ? C.gold : C.ink, f.kind === "boss" ? 22 : 13);
    g.noise(f.kind === "boss" ? 0.45 : 0.1, f.kind === "boss" ? 0.14 : 0.06); g.tone(f.kind === "boss" ? 110 : 260, f.kind === "boss" ? 0.5 : 0.1, { type: "square", slide: 70, vol: 0.05 });
    if (f.kind === "boss") g.shake(14);
    if (Math.random() < k.drop) {
      var r = Math.random(), type = r < 0.5 && s.weapon < 3 ? "weapon" : r < 0.72 ? "shield" : r < 0.9 || s.lives >= 3 ? "bomb" : "heart";
      if (type === "shield" && s.shield) type = "bomb";
      s.drops.push({ k: type, x: f.x, y: f.y, t: 0 });
    }
  }

  function take(g, d) {
    if (d.k === "weapon") { s.weapon = Math.min(3, s.weapon + 1); g.float(s.weapon === 3 ? "Triple shot" : "Double shot", d.x, PY - 34, C.accent, 16); }
    else if (d.k === "shield") { s.shield = true; g.float("Shield", d.x, PY - 34, C.mint, 16); }
    else if (d.k === "heart") { s.lives = Math.min(3, s.lives + 1); g.float("+1 life", d.x, PY - 34, PINK, 16); }
    else {                                   // a fork: hits everything on screen and clears incoming shots
      s.flash = 0.35; s.shots = []; g.shake(10); g.noise(0.4, 0.13); g.float("FORK! All packets hit", W / 2, 300, C.gold, 20);
      for (var i = s.foes.length - 1; i >= 0; i--) { var f = s.foes[i]; f.hp -= 4; f.hit = 0.12; if (f.hp <= 0) kill(g, f, i); }
    }
    g.tone(440, 0.09, { type: "triangle", vol: 0.07 }); g.tone(660, 0.09, { type: "triangle", vol: 0.07, delay: 0.08 }); g.tone(880, 0.16, { type: "triangle", vol: 0.07, delay: 0.16 });
  }

  function poly(ctx, x, y, r, n, rot) { ctx.beginPath(); for (var i = 0; i < n; i++) { var a = rot + i * TAU / n; ctx.lineTo(x + Math.cos(a) * r, y + Math.sin(a) * r); } ctx.closePath(); }

  function drawFoe(g, ctx, f) {
    var k = KIND[f.kind], col = f.hit > 0 ? (f.r > 20 ? "#ffc9cf" : "#ffffff") : k.color, x = f.x, y = f.y;
    ctx.fillStyle = col; ctx.shadowColor = k.color; ctx.shadowBlur = 10;
    if (f.kind === "drone") poly(ctx, x, y, f.r, 4, f.t * 2);
    else if (f.kind === "zig") poly(ctx, x, y, f.r + 2, 3, Math.PI / 2);
    else if (f.kind === "shooter") poly(ctx, x, y, f.r, 6, 0);
    else if (f.kind === "tank") g.rr(x - f.r, y - f.r * 0.8, f.r * 2, f.r * 1.6, 7);
    else poly(ctx, x, y, f.r, 8, Math.PI / 8);
    ctx.fill(); ctx.shadowBlur = 0;
    ctx.fillStyle = "rgba(2,8,11,0.78)";
    if (f.kind === "boss") {
      ctx.beginPath(); ctx.ellipse(x, y, 24, 15, 0, 0, TAU); ctx.fill();
      ctx.fillStyle = "#fff"; ctx.beginPath(); ctx.ellipse(x, y, 17, 10, 0, 0, TAU); ctx.fill();
      var d = Math.atan2(PY - y, s.x - x);
      ctx.fillStyle = "#300"; ctx.beginPath(); ctx.arc(x + Math.cos(d) * 7, y + Math.sin(d) * 4, 6, 0, TAU); ctx.fill();
    } else { ctx.beginPath(); ctx.arc(x, y + (f.kind === "zig" ? -2 : 0), f.r * 0.36, 0, TAU); ctx.fill(); }
    if (f.kind === "tank" && f.hp < f.max) {
      ctx.fillStyle = "rgba(0,0,0,0.5)"; ctx.fillRect(x - f.r, y - f.r - 9, f.r * 2, 4);
      ctx.fillStyle = ORANGE; ctx.fillRect(x - f.r, y - f.r - 9, f.r * 2 * Math.max(0, f.hp / f.max), 4);
    }
  }

  A.run({
    peek: function () { return s; },   // for the automated tests
    id: "guard", title: "Node Guard", tagline: "Keep the network clean",
    help: ["Your node fires by itself.", "Steer with the mouse, a finger or the arrow keys.", "Stop junk packets getting past you.", "Grab the drops. Every fifth wave is a 51% attack."],
    init: function (g) {
      s = { x: W / 2, lives: 3, inv: 0, weapon: 1, shield: false, fireT: 0, bullets: [], foes: [], shots: [], drops: [], wave: 1, queue: [], spawnT: 0, inter: 1.8, kills: 0, flash: 0 };
      buildWave(g);
    },
    update: function (g, dt) {
      var inp = g.input, i, j, f, b, d;
      s.inv = Math.max(0, s.inv - dt); s.flash = Math.max(0, s.flash - dt);
      if (inp.left || inp.right) s.x += ((inp.right ? 1 : 0) - (inp.left ? 1 : 0)) * 440 * dt;
      else if (inp.source === "pointer" && inp.pseen) {
        if (inp.ptype === "mouse") s.x += (inp.px - s.x) * Math.min(1, dt * 20);
        else s.x += inp.dx * 1.3;             // a finger drags the node without having to sit on top of it
      }
      inp.dx = inp.dy = 0;
      s.x = g.clamp(s.x, 22, W - 22);

      if ((s.fireT -= dt) <= 0) {
        s.fireT = 0.2;
        if (s.weapon === 2) s.bullets.push({ x: s.x - 9, y: PY - 16, vx: 0 }, { x: s.x + 9, y: PY - 16, vx: 0 });
        else { s.bullets.push({ x: s.x, y: PY - 20, vx: 0 }); if (s.weapon === 3) s.bullets.push({ x: s.x - 10, y: PY - 14, vx: -95 }, { x: s.x + 10, y: PY - 14, vx: 95 }); }
        g.tone(880, 0.035, { type: "square", vol: 0.012, slide: 620 });
      }

      if (s.inter > 0) s.inter -= dt;
      else if (s.queue.length) { if ((s.spawnT -= dt) <= 0) { addFoe(g, s.queue.shift()); s.spawnT = Math.max(0.3, 0.95 - s.wave * 0.045) * g.rand(0.75, 1.25); } }
      else if (!s.foes.length) {              // wave cleared
        var bonus = 50 * s.wave;
        g.add(bonus); g.float("Wave " + s.wave + " cleared  +" + bonus, W / 2, 280, C.mint, 19);
        g.tone(523, 0.1, { type: "triangle", vol: 0.08 }); g.tone(784, 0.2, { type: "triangle", vol: 0.08, delay: 0.1 });
        s.wave++; s.inter = 2; buildWave(g);
      }

      for (i = s.bullets.length - 1; i >= 0; i--) { b = s.bullets[i]; b.y -= 700 * dt; b.x += b.vx * dt; if (b.y < -12) s.bullets.splice(i, 1); }

      for (i = s.foes.length - 1; i >= 0; i--) {
        f = s.foes[i]; f.t += dt; f.hit = Math.max(0, f.hit - dt);
        if (f.kind === "zig") { f.y += f.vy * dt; f.x = f.x0 + Math.sin(f.t * 2.4) * 72; }
        else if (f.kind === "shooter") {
          if (f.y < f.stop || f.stay <= 0) f.y += f.vy * dt;
          else { f.stay -= dt; f.x += f.vx * dt; if (f.x < 30 || f.x > W - 30) f.vx = -f.vx; }
        } else if (f.kind === "boss") {
          if (f.y < 122) f.y += f.vy * dt; else f.x = W / 2 + Math.sin(f.t * 0.8) * 150;
          if ((f.call -= dt) <= 0 && f.hp < f.max / 2) { f.call = 4; s.queue.push("drone", "drone"); }
        } else { f.y += f.vy * dt; f.x += (f.vx || 0) * dt; if (f.x < 16 || f.x > W - 16) f.vx = -f.vx; }

        if ((f.kind === "shooter" || f.kind === "boss") && f.y > 60 && (f.fire -= dt) <= 0) {
          var a = Math.atan2(PY - f.y, s.x - f.x), sp = 210 + s.wave * 5, spread = f.kind === "boss" ? [-0.3, 0, 0.3] : [0];
          for (j = 0; j < spread.length; j++) s.shots.push({ x: f.x, y: f.y + f.r * 0.6, vx: Math.cos(a + spread[j]) * sp, vy: Math.sin(a + spread[j]) * sp });
          f.fire = f.kind === "boss" ? Math.max(0.9, 1.6 - s.wave * 0.02) : Math.max(1.1, 2 - s.wave * 0.05);
          g.tone(240, 0.09, { type: "sawtooth", vol: 0.03, slide: 120 });
        }

        for (j = s.bullets.length - 1; j >= 0; j--) {
          b = s.bullets[j];
          if (Math.abs(b.x - f.x) < f.r + 3 && Math.abs(b.y - f.y) < f.r + 6) {
            s.bullets.splice(j, 1); f.hp--; f.hit = 0.07;
            g.burst(b.x, b.y, C.mint, 2, { speed: 90, gravity: 0, life: 0.25 });
            if (f.hp <= 0) break;
          }
        }
        if (f.hp <= 0) { kill(g, f, i); continue; }
        if (Math.abs(f.x - s.x) < f.r + 15 && Math.abs(f.y - PY) < f.r + 14) {
          if (f.kind !== "boss") { s.foes.splice(i, 1); g.burst(f.x, f.y, KIND[f.kind].color, 10, { gravity: 0 }); }
          hurt(g); if (s.lives <= 0) return;
          continue;
        }
        if (f.y - f.r > H) {                  // it got past the node
          s.foes.splice(i, 1);
          g.float("Packet got through", g.clamp(f.x, 80, W - 80), H - 24, C.danger, 13);
          s.inv = 0; hurt(g); if (s.lives <= 0) return;
        }
      }

      for (i = s.shots.length - 1; i >= 0; i--) {
        b = s.shots[i]; b.x += b.vx * dt; b.y += b.vy * dt;
        if (b.y > H + 10 || b.x < -10 || b.x > W + 10 || b.y < -10) { s.shots.splice(i, 1); continue; }
        if (Math.abs(b.x - s.x) < 15 && Math.abs(b.y - PY) < 15) { s.shots.splice(i, 1); hurt(g); if (s.lives <= 0) return; }
      }
      for (i = s.drops.length - 1; i >= 0; i--) {
        d = s.drops[i]; d.y += 125 * dt; d.t += dt;
        if (Math.abs(d.x - s.x) < 32 && Math.abs(d.y - PY) < 30) { s.drops.splice(i, 1); take(g, d); }
        else if (d.y > H + 20) s.drops.splice(i, 1);
      }
    },
    draw: function (g, ctx) {
      var i, b, d, x = s.x;
      g.bg();
      ctx.fillStyle = "rgba(63,223,232,0.07)"; ctx.fillRect(0, PY + 34, W, 2);
      ctx.fillStyle = C.mint;
      for (i = 0; i < s.bullets.length; i++) { b = s.bullets[i]; ctx.fillRect(b.x - 1.5, b.y - 7, 3, 13); }
      for (i = 0; i < s.foes.length; i++) { drawFoe(g, ctx, s.foes[i]); }
      for (i = 0; i < s.shots.length; i++) {
        b = s.shots[i];
        ctx.fillStyle = C.danger; ctx.beginPath(); ctx.arc(b.x, b.y, 5.5, 0, TAU); ctx.fill();
        ctx.fillStyle = "#ffd9de"; ctx.beginPath(); ctx.arc(b.x, b.y, 2.2, 0, TAU); ctx.fill();
      }
      for (i = 0; i < s.drops.length; i++) {
        d = s.drops[i];
        var col = d.k === "weapon" ? C.accent : d.k === "shield" ? C.mint : d.k === "bomb" ? C.gold : PINK, yy = d.y + Math.sin(d.t * 6) * 2;
        ctx.shadowColor = col; ctx.shadowBlur = 12; ctx.fillStyle = C.panel; ctx.beginPath(); ctx.arc(d.x, yy, 14, 0, TAU); ctx.fill(); ctx.shadowBlur = 0;
        ctx.strokeStyle = col; ctx.lineWidth = 2.5; ctx.stroke();
        g.text(d.k === "weapon" ? "W" : d.k === "shield" ? "S" : d.k === "bomb" ? "F" : "♥", d.x, yy + 5.5, 15, col, "center", 700);
      }
      // the node
      if (!(s.inv > 0 && Math.floor(g.time * 14) % 2 === 0)) {
        ctx.fillStyle = "rgba(118,252,242," + (0.5 + 0.3 * Math.sin(g.time * 30)) + ")";
        ctx.beginPath(); ctx.moveTo(x - 6, PY + 15); ctx.lineTo(x, PY + 27 + 4 * Math.sin(g.time * 40)); ctx.lineTo(x + 6, PY + 15); ctx.fill();
        ctx.fillStyle = C.accent; ctx.shadowColor = C.accent; ctx.shadowBlur = 14;
        ctx.beginPath(); ctx.moveTo(x, PY - 24); ctx.lineTo(x + 22, PY + 16); ctx.lineTo(x, PY + 8); ctx.lineTo(x - 22, PY + 16); ctx.closePath(); ctx.fill();
        ctx.shadowBlur = 0;
        g.coin(x, PY + 1, 10);
      }
      if (s.shield) { ctx.strokeStyle = C.mint; ctx.lineWidth = 2.5; ctx.shadowColor = C.mint; ctx.shadowBlur = 12; ctx.beginPath(); ctx.arc(x, PY, 31, 0, TAU); ctx.stroke(); ctx.shadowBlur = 0; }
      if (s.flash > 0) { ctx.fillStyle = "rgba(255,209,102," + s.flash * 1.4 + ")"; ctx.fillRect(0, 0, W, H); }
      if (s.inter > 0 && g.playing) {
        ctx.globalAlpha = Math.min(1, s.inter * 1.5);
        g.text(s.wave % 5 === 0 ? "51% ATTACK INCOMING" : "WAVE " + s.wave, W / 2, 330, s.wave % 5 === 0 ? 26 : 34, s.wave % 5 === 0 ? C.danger : C.ink, "center", 700);
        ctx.globalAlpha = 1;
      }
    },
    hud: function (g, ctx) {
      var boss = null, i;
      for (i = 0; i < s.foes.length; i++) if (s.foes[i].kind === "boss") boss = s.foes[i];
      g.hearts(s.lives);
      g.text("WAVE " + s.wave, W / 2, 50, 12, C.muted, "center", 600);
      if (boss) {
        g.text("51% ATTACK", W / 2, 76, 11, C.danger, "center", 700);
        g.rr(90, 82, W - 180, 7, 3.5); ctx.fillStyle = "rgba(255,255,255,0.14)"; ctx.fill();
        g.rr(90, 82, (W - 180) * Math.max(0, boss.hp / boss.max), 7, 3.5); ctx.fillStyle = C.danger; ctx.fill();
      }
    }
  });
})();
