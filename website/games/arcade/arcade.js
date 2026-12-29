/* Monzero Arcade: the small shared engine behind the games in /games/.
   One fixed 480x720 playfield scaled to the screen; keyboard, mouse and touch input; generated
   sounds (no audio files); particles; pause; and a best score kept in this browser only.
   A game calls MZArcade.run({ id, title, tagline, help, init, update, draw, action }). */
(function () {
  "use strict";
  var W = 480, H = 720, TAU = Math.PI * 2;
  var C = { bg: "#041015", bg2: "#08202a", panel: "#0b1a20", line: "#1d3a43", ink: "#f1f8f8", muted: "#8fa9ad",
            accent: "#3fdfe8", mint: "#76fcf2", gold: "#ffd166", danger: "#ff5d73", violet: "#b48cff", dark: "#04262b" };

  function clamp(v, a, b) { return v < a ? a : v > b ? b : v; }
  function rand(a, b) { return a + Math.random() * (b - a); }
  function pick(list) { return list[(Math.random() * list.length) | 0]; }
  function fmt(n) { return Math.floor(n).toLocaleString("en-US"); }
  function load(key) { try { return localStorage.getItem("mz-arcade-" + key); } catch (e) { return null; } }
  function save(key, value) { try { localStorage.setItem("mz-arcade-" + key, String(value)); } catch (e) { /* private mode */ } }

  // ---- sound: made on the fly, and only after the player has touched the game
  var actx = null, noiseBuf = null, muted = load("muted") === "1";
  function unlock() {
    if (!actx) { var A = window.AudioContext || window.webkitAudioContext; if (A) { try { actx = new A(); } catch (e) { actx = null; } } }
    if (actx && actx.state === "suspended") actx.resume();
  }
  function tone(freq, dur, o) {
    if (muted || !actx) return;
    o = o || {};
    var t = actx.currentTime + (o.delay || 0), osc = actx.createOscillator(), gain = actx.createGain();
    osc.type = o.type || "square";
    osc.frequency.setValueAtTime(freq, t);
    if (o.slide) osc.frequency.exponentialRampToValueAtTime(Math.max(30, o.slide), t + dur);
    gain.gain.setValueAtTime(o.vol || 0.06, t);
    gain.gain.exponentialRampToValueAtTime(0.0001, t + dur);
    osc.connect(gain); gain.connect(actx.destination);
    osc.start(t); osc.stop(t + dur + 0.02);
  }
  function noise(dur, vol) {
    if (muted || !actx) return;
    if (!noiseBuf) {
      noiseBuf = actx.createBuffer(1, Math.floor(actx.sampleRate * 0.5), actx.sampleRate);
      var d = noiseBuf.getChannelData(0);
      for (var i = 0; i < d.length; i++) d[i] = Math.random() * 2 - 1;
    }
    var src = actx.createBufferSource(), gain = actx.createGain(), t = actx.currentTime;
    src.buffer = noiseBuf;
    gain.gain.setValueAtTime(vol || 0.08, t);
    gain.gain.exponentialRampToValueAtTime(0.0001, t + dur);
    src.connect(gain); gain.connect(actx.destination);
    src.start(t); src.stop(t + Math.min(dur, 0.49));
  }

  function run(game) {
    var canvas = document.getElementById("arcade-canvas");
    if (!canvas || !canvas.getContext) return;
    var ctx = canvas.getContext("2d");
    var font = getComputedStyle(document.body).fontFamily || "sans-serif";
    var pauseBtn = document.getElementById("arcade-pause"), soundBtn = document.getElementById("arcade-sound"),
        shareBtn = document.getElementById("arcade-share"), statusEl = document.getElementById("arcade-status");
    var reduce = window.matchMedia && window.matchMedia("(prefers-reduced-motion: reduce)").matches;
    var finger = window.matchMedia && window.matchMedia("(hover: none) and (pointer: coarse)").matches;   // a phone or tablet without a keyboard
    var state = "ready", time = 0, stateTime = 0, score = 0, best = Math.floor(+load("best-" + game.id)) || 0, newBest = false, overNote = "";
    var scale = 1, shakeAmt = 0, particles = [], floats = [], zeros = [];
    var input = { left: false, right: false, up: false, down: false, fire: false, px: W / 2, py: H / 2, pdown: false, pseen: false,
                  ptype: "mouse", dx: 0, dy: 0, source: "pointer" };
    var emblem = new Image();
    emblem.src = "/assets/monzero-emblem-20261026-96.webp";
    for (var z = 0; z < 34; z++) zeros.push({ x: rand(0, W), y: rand(0, H), s: rand(10, 24), v: rand(5, 18), a: rand(0.025, 0.075) });

    // ---- what a game can use
    var api = {
      W: W, H: H, C: C, input: input, height: null,
      clamp: clamp, rand: rand, pick: pick, fmt: fmt, tone: tone, noise: noise,
      get time() { return time; },
      get score() { return score; },
      get playing() { return state === "playing" || state === "paused"; },
      add: function (n) { score += n; },
      shake: function (n) {
        if (reduce) return;
        shakeAmt = Math.max(shakeAmt, n);
        if (!muted && input.ptype === "touch" && navigator.vibrate) { try { navigator.vibrate(15); } catch (e) { /* not allowed */ } }
      },
      burst: function (x, y, color, n, o) {
        o = o || {};
        for (var i = 0; i < n; i++) {
          var a = rand(0, TAU), sp = rand(o.min || 40, o.speed || 220);
          particles.push({ x: x, y: y, vx: Math.cos(a) * sp, vy: Math.sin(a) * sp - (o.up || 0), t: 0, life: rand(0.25, o.life || 0.7),
                           size: rand(2, o.size || 4.5), color: color, g: o.gravity == null ? 320 : o.gravity });
        }
        if (particles.length > 420) particles.splice(0, particles.length - 420);
      },
      float: function (text, x, y, color, size) { floats.push({ text: text, x: clamp(x, 40, W - 40), y: y, color: color || C.ink, size: size || 15, t: 0 }); },
      text: function (str, x, y, size, color, align, weight) {
        ctx.font = (weight || 600) + " " + size + "px " + font;
        ctx.textAlign = align || "left"; ctx.textBaseline = "alphabetic";
        ctx.fillStyle = color || C.ink;
        ctx.fillText(str, x, y);
      },
      hearts: function (lives) {       // three lives, top centre
        for (var i = 0; i < 3; i++) api.text("♥", W / 2 - 22 + i * 22, 28, 20, i < lives ? "#ff7d95" : "rgba(255,255,255,0.2)", "center", 700);
      },
      rr: function (x, y, w, h, r) {   // rounded rectangle path
        ctx.beginPath();
        if (w <= 0 || h <= 0) return;
        r = Math.max(0, Math.min(r, w / 2, h / 2));
        ctx.moveTo(x + r, y);
        ctx.arcTo(x + w, y, x + w, y + h, r); ctx.arcTo(x + w, y + h, x, y + h, r);
        ctx.arcTo(x, y + h, x, y, r); ctx.arcTo(x, y, x + w, y, r);
        ctx.closePath();
      },
      coin: function (x, y, r) {       // the Monzero emblem as a coin
        if (emblem.complete && emblem.naturalWidth) { ctx.drawImage(emblem, x - r, y - r, r * 2, r * 2); return; }
        ctx.fillStyle = C.accent; ctx.beginPath(); ctx.arc(x, y, r, 0, TAU); ctx.fill();
        ctx.fillStyle = C.dark; ctx.font = "700 " + Math.round(r * 1.1) + "px " + font; ctx.textAlign = "center"; ctx.textBaseline = "middle";
        ctx.fillText("M", x, y + 1);
      },
      bg: function (top, bottom) {     // night gradient with slowly falling zeros
        var g = ctx.createLinearGradient(0, 0, 0, H);
        g.addColorStop(0, top || C.bg); g.addColorStop(1, bottom || C.bg2);
        ctx.fillStyle = g; ctx.fillRect(0, 0, W, H);
        ctx.textAlign = "center"; ctx.textBaseline = "middle";
        for (var i = 0; i < zeros.length; i++) {
          var o = zeros[i];
          ctx.font = "500 " + (o.s | 0) + "px " + font;
          ctx.fillStyle = "rgba(118,252,242," + o.a + ")";
          ctx.fillText("0", o.x, o.y);
        }
      },
      over: function (note) {
        if (state !== "playing") return;
        overNote = note || ""; score = Math.floor(score);
        if (score > best) { best = score; newBest = true; save("best-" + game.id, best); }
        setState("over");
        input.pdown = false; input.fire = false;
        if (newBest) { tone(523, 0.12, { type: "triangle", vol: 0.09 }); tone(659, 0.12, { type: "triangle", vol: 0.09, delay: 0.12 }); tone(784, 0.3, { type: "triangle", vol: 0.09, delay: 0.24 }); }
        else { tone(330, 0.18, { type: "triangle", vol: 0.08 }); tone(220, 0.4, { type: "triangle", vol: 0.08, delay: 0.16 }); }
        if (statusEl) statusEl.textContent = game.title + ": game over. Score " + fmt(score) + ". Best " + fmt(best) + ".";
        if (shareBtn) shareBtn.hidden = false;
      }
    };

    // ---- states
    function setState(next) {
      state = next; stateTime = 0;
      canvas.classList.toggle("is-playing", state === "playing");   // the stylesheet stops page scrolling over the game only while playing
      document.body.classList.toggle("arcade-playing", state === "playing");   // and hides the site's floating colour button, which sits over a corner of the game on phones
      if (pauseBtn) { pauseBtn.disabled = !(state === "playing" || state === "paused"); pauseBtn.textContent = state === "paused" ? "Resume" : "Pause"; }
    }
    function start() {
      score = 0; newBest = false; overNote = ""; particles = []; floats = []; shakeAmt = 0;
      input.dx = input.dy = 0; input.fire = false;
      game.init(api);
      setState("playing");
      if (shareBtn) shareBtn.hidden = true;
      var r = canvas.getBoundingClientRect();    // bring the whole game on screen if part of it is cut off
      if ((r.top < 0 || r.bottom > window.innerHeight) && canvas.scrollIntoView) canvas.scrollIntoView({ block: r.height > window.innerHeight - 90 ? "end" : "center", behavior: reduce ? "auto" : "smooth" });
      tone(392, 0.09, { type: "triangle", vol: 0.08 }); tone(587, 0.14, { type: "triangle", vol: 0.08, delay: 0.09 });
    }
    function pause() { if (state === "playing") { setState("paused"); input.pdown = false; input.fire = false; } }
    function resume() { if (state === "paused") setState("playing"); }
    function press() {      // a tap, click, Space or Enter while not playing
      if (state === "ready") start();
      else if (state === "paused") resume();
      else if (state === "over" && stateTime > 0.7) start();
    }
    function setMuted(m) {
      muted = m; save("muted", m ? "1" : "0");
      if (soundBtn) { soundBtn.textContent = m ? "Sound: off" : "Sound: on"; soundBtn.setAttribute("aria-pressed", m ? "false" : "true"); }
    }

    // ---- input
    function pos(e) { var r = canvas.getBoundingClientRect(); return { x: (e.clientX - r.left) / r.width * W, y: (e.clientY - r.top) / r.height * H }; }
    canvas.addEventListener("pointerdown", function (e) {
      if (e.button) return;
      if (e.pointerType === "mouse") unlock();
      var p = pos(e);
      input.px = p.x; input.py = p.y; input.ptype = e.pointerType || "mouse"; input.pseen = true; input.source = "pointer";
      if (state !== "playing") return;          // starting and resuming is done by the click below
      e.preventDefault();
      try { canvas.focus({ preventScroll: true }); canvas.setPointerCapture(e.pointerId); } catch (err) { /* older browsers */ }
      input.pdown = true;
      if (game.action) game.action(api, p.x, p.y);
    });
    canvas.addEventListener("click", function () { if (state !== "playing") { unlock(); press(); } });
    canvas.addEventListener("pointermove", function (e) {
      var p = pos(e);
      if (input.pdown) { input.dx += p.x - input.px; input.dy += p.y - input.py; }
      input.px = p.x; input.py = p.y; input.ptype = e.pointerType || "mouse"; input.pseen = true; input.source = "pointer";
    });
    function release() { input.pdown = false; }
    canvas.addEventListener("pointerup", function () { unlock(); release(); });
    canvas.addEventListener("pointercancel", release);
    canvas.addEventListener("contextmenu", function (e) { e.preventDefault(); });

    var KEYS = { ArrowLeft: "left", a: "left", A: "left", ArrowRight: "right", d: "right", D: "right",
                 ArrowUp: "up", w: "up", W: "up", ArrowDown: "down", s: "down", S: "down" };
    document.addEventListener("keydown", function (e) {
      if (e.altKey || e.ctrlKey || e.metaKey) return;
      var t = e.target, tag = t && t.tagName;
      if (tag === "INPUT" || tag === "TEXTAREA" || tag === "SELECT" || (t && t.isContentEditable)) return;
      var k = e.key;
      if (KEYS[k]) {
        if (state === "playing") { input[KEYS[k]] = true; input.source = "keys"; e.preventDefault(); }
        return;
      }
      if (k === " " || k === "Spacebar" || k === "Enter") {
        if (tag === "BUTTON" || tag === "A" || tag === "SUMMARY") return;   // let buttons and links work
        unlock();
        if (state === "playing") {
          e.preventDefault();
          if (k !== "Enter") { input.fire = true; if (!e.repeat && game.action) game.action(api); }
        } else if (!e.repeat) { e.preventDefault(); press(); }
        return;
      }
      if (k === "p" || k === "P") { if (state === "playing") pause(); else resume(); }
      else if (k === "Escape") pause();
      else if (k === "m" || k === "M") setMuted(!muted);
    });
    document.addEventListener("keyup", function (e) {
      if (KEYS[e.key]) input[KEYS[e.key]] = false;
      if (e.key === " " || e.key === "Spacebar") input.fire = false;
    });
    function away() { input.left = input.right = input.up = input.down = input.fire = input.pdown = false; pause(); }
    window.addEventListener("blur", away);
    document.addEventListener("visibilitychange", function () { if (document.hidden) away(); });

    function backToGame(e) { if (e.detail > 0) { try { canvas.focus({ preventScroll: true }); } catch (err) { /* older browsers */ } } }
    if (pauseBtn) pauseBtn.addEventListener("click", function (e) { if (state === "playing") pause(); else resume(); backToGame(e); });
    if (soundBtn) soundBtn.addEventListener("click", function (e) { unlock(); setMuted(!muted); backToGame(e); });
    if (shareBtn) shareBtn.addEventListener("click", function (e) {
      backToGame(e);
      var text = "I scored " + fmt(score) + " in " + game.title + " at the Monzero Arcade.", url = location.origin + location.pathname;
      var done = function (msg) { shareBtn.textContent = msg; setTimeout(function () { shareBtn.textContent = "Share score"; }, 1800); };
      if (navigator.share) navigator.share({ title: game.title, text: text, url: url }).catch(function () { /* cancelled */ });
      else if (navigator.clipboard) navigator.clipboard.writeText(text + " " + url).then(function () { done("Copied"); }, function () { done("Could not copy"); });
    });
    setMuted(muted);

    // ---- loop
    function resize() {
      var r = canvas.getBoundingClientRect(), dpr = Math.min(window.devicePixelRatio || 1, 2.5);
      var w = Math.max(120, Math.round(r.width * dpr)), h = Math.round(w * H / W);
      if (canvas.width !== w || canvas.height !== h) { canvas.width = w; canvas.height = h; }
      scale = w / W;
    }
    function step(dt) {
      time += dt; stateTime += dt;
      if (state === "paused") return;
      for (var i = 0; i < zeros.length; i++) { var o = zeros[i]; o.y += o.v * dt; if (o.y > H + 20) { o.y = -20; o.x = rand(0, W); } }
      if (state === "playing") game.update(api, dt);
      for (i = particles.length - 1; i >= 0; i--) {
        var p = particles[i];
        p.t += dt; p.vy += p.g * dt; p.x += p.vx * dt; p.y += p.vy * dt;
        if (p.t >= p.life) particles.splice(i, 1);
      }
      for (i = floats.length - 1; i >= 0; i--) { floats[i].t += dt; floats[i].y -= 34 * dt; if (floats[i].t > 1.1) floats.splice(i, 1); }
      shakeAmt *= Math.pow(0.004, dt);
    }
    function overlay() {
      ctx.fillStyle = state === "ready" ? "rgba(2,7,12,0.82)" : "rgba(2,7,12,0.74)"; ctx.fillRect(0, 0, W, H);
      var blink = 0.55 + 0.45 * Math.sin(time * 4.2), y;
      if (state === "ready") {
        api.coin(W / 2, 168, 38);
        api.text(game.title, W / 2, 252, 38, C.ink, "center", 700);
        api.text(game.tagline || "", W / 2, 282, 16, C.mint, "center", 500);
        y = 344;
        for (var i = 0; i < (game.help || []).length; i++, y += 28) api.text(game.help[i], W / 2, y, 15, C.muted, "center", 500);
        if (best > 0) api.text("Your best: " + fmt(best), W / 2, y + 20, 15, C.gold, "center", 600);
        ctx.globalAlpha = blink; api.text(finger ? "Tap to start" : "Click or press Space to start", W / 2, 600, 19, C.accent, "center", 700); ctx.globalAlpha = 1;
      } else if (state === "paused") {
        api.text("Paused", W / 2, 330, 38, C.ink, "center", 700);
        ctx.globalAlpha = blink; api.text(finger ? "Tap to carry on" : "Click or press P to carry on", W / 2, 380, 17, C.accent, "center", 600); ctx.globalAlpha = 1;
      } else {
        api.text(game.overTitle || "Game over", W / 2, 248, 36, C.ink, "center", 700);
        if (overNote) api.text(overNote, W / 2, 280, 15, C.muted, "center", 500);
        api.text("SCORE", W / 2, 336, 12, C.muted, "center", 600);
        api.text(fmt(score), W / 2, 388, 52, newBest ? C.gold : C.ink, "center", 700);
        api.text(newBest ? "New best score!" : "Best: " + fmt(best), W / 2, 424, 16, newBest ? C.gold : C.muted, "center", 600);
        if (stateTime > 0.7) { ctx.globalAlpha = blink; api.text(finger ? "Tap to play again" : "Click or press Space to play again", W / 2, 600, 18, C.accent, "center", 700); ctx.globalAlpha = 1; }
      }
    }
    function render() {
      ctx.setTransform(scale, 0, 0, scale, 0, 0);
      ctx.globalAlpha = 1; ctx.shadowBlur = 0;
      ctx.save();
      if (shakeAmt > 0.3) ctx.translate(rand(-shakeAmt, shakeAmt), rand(-shakeAmt, shakeAmt));
      game.draw(api, ctx);
      for (var i = 0; i < particles.length; i++) {
        var p = particles[i];
        ctx.globalAlpha = Math.max(0, 1 - p.t / p.life); ctx.fillStyle = p.color;
        ctx.fillRect(p.x - p.size / 2, p.y - p.size / 2, p.size, p.size);
      }
      ctx.globalAlpha = 1;
      for (i = 0; i < floats.length; i++) {
        var f = floats[i];
        ctx.globalAlpha = Math.max(0, 1 - f.t / 1.1); api.text(f.text, f.x, f.y, f.size, f.color, "center", 700);
      }
      ctx.globalAlpha = 1;
      ctx.restore();
      // score bar
      var g = ctx.createLinearGradient(0, 0, 0, 60);
      g.addColorStop(0, "rgba(2,7,12,0.9)"); g.addColorStop(1, "rgba(2,7,12,0)");
      ctx.fillStyle = g; ctx.fillRect(0, 0, W, 60);
      api.text("SCORE", 14, 17, 10, C.muted, "left", 600); api.text(fmt(score), 14, 41, 23, C.ink, "left", 700);
      api.text("BEST", W - 14, 17, 10, C.muted, "right", 600);
      api.text(fmt(Math.max(best, score)), W - 14, 41, 23, score > best && score > 0 ? C.gold : C.ink, "right", 700);
      if (game.hud) game.hud(api, ctx);
      if (state !== "playing") overlay();
    }
    var last = 0;
    function frame(ts) {
      requestAnimationFrame(frame);
      var dt = last ? Math.min(0.034, Math.max(0, (ts - last) / 1000)) : 0.016;
      last = ts;
      step(dt); render();
    }

    // The real chain height, for games that like to show it. Missing is fine.
    if (window.fetch) fetch("/api/v1/network/stats/", { cache: "no-store" }).then(function (r) { return r.ok ? r.json() : null; }).then(function (d) {
      var h = d && d.data && Number(d.data.height);
      if (h > 0 && isFinite(h)) api.height = Math.floor(h);
    }).catch(function () { /* offline: games count from zero */ });

    game.init(api);
    setState("ready");
    resize();
    window.addEventListener("resize", resize);
    if (window.ResizeObserver) new ResizeObserver(resize).observe(canvas);
    requestAnimationFrame(frame);

    // For the project's automated tests.
    window.MZArcade.debug = {
      api: api, game: game, state: function () { return state; }, start: start, press: press,
      step: function (n, dt) { for (var i = 0; i < n; i++) step(dt || 1 / 60); render(); }
    };
  }

  window.MZArcade = { run: run, W: W, H: H, C: C, TAU: TAU, clamp: clamp, rand: rand, pick: pick, fmt: fmt };
})();
