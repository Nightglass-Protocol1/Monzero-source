"""Write the Monzero Arcade game pages (website/games/<slug>/index.html) from one template.

  python3 -I utils/website/arcade_pages.py
  python3 -I utils/website/nav_submenus.py     # fills in the site header and shared styles
  python3 -I utils/website/seo.py              # canonical link, preview tags, sitemap

Run all three, in that order, after changing a game's text here. The games themselves are the
scripts in website/games/arcade/; bump REV when one of those or arcade.css changes.
"""
import html
import json
from pathlib import Path

WEBSITE = Path(__file__).resolve().parents[2] / "website"
REV = "20261228d"
SHOT = "20261228"   # date in the picture file names

GAMES = [
    {
        "slug": "chain-stack", "id": "stack", "name": "Chain Stack",
        "title": "Chain Stack: free block-stacking arcade game | Monzero",
        "description": "Play Chain Stack free in your browser: drop each sliding block onto the chain and build the tallest tower you can. No sign-up, works on phone and desktop.",
        "lead": "Drop each sliding block onto the chain. Whatever hangs over the edge is cut off, so the chain gets narrower with every miss. How tall can you build?",
        "tile": "Drop each block onto the chain. How tall can you build?",
        "aria": "Chain Stack game. Press Space or tap to drop the sliding block onto the stack.",
        "how": ["A block slides across the top of the chain. Tap, click or press <kbd>Space</kbd> to drop it.",
                "The part that hangs over the edge is cut off, and the next block is only as wide as what is left.",
                "Land a block exactly and it keeps its full width, with bonus points. Three perfect drops in a row start winning width back.",
                "Blocks slide faster the taller the chain gets. Miss the chain completely and the run is over."],
        "tip": "Watch the edges of the block below, not the moving block, and drop a moment early at higher speeds.",
    },
    {
        "slug": "coin-catch", "id": "catch", "name": "Coin Catch",
        "title": "Coin Catch: free coin-catching arcade game | Monzero",
        "description": "Play Coin Catch free in your browser: catch falling XMZ coins in your wallet, dodge the trackers and build a streak for a ×5 score. No sign-up needed.",
        "lead": "XMZ is raining down. Catch it in your wallet, keep clear of the red trackers, and build a streak to multiply your score.",
        "tile": "Catch falling XMZ in your wallet and dodge the trackers.",
        "aria": "Coin Catch game. Move the wallet with the left and right arrow keys, the mouse or a finger to catch falling coins and avoid the red trackers.",
        "how": ["Move your wallet with the mouse, a finger, or the <kbd>←</kbd> <kbd>→</kbd> keys (<kbd>A</kbd> and <kbd>D</kbd> work too).",
                "Coins score 10 and gold blocks 50. Every 8 catches in a row raise your multiplier, up to ×5. Let a coin fall and the streak resets.",
                "Red spiky trackers cost a life. You have three.",
                "Power-ups: the shield blocks one tracker, the magnet pulls coins to you, and a heart gives a life back.",
                "Every so often a block is found and it rains nothing but coins for a few seconds."],
        "tip": "A missed coin only costs your streak, but a tracker costs a life. When in doubt, let the coin go.",
    },
    {
        "slug": "node-guard", "id": "guard", "name": "Node Guard",
        "title": "Node Guard: free space-shooter arcade game | Monzero",
        "description": "Play Node Guard free in your browser: steer your node, shoot down waves of junk packets, collect power-ups and beat the 51% attack boss. No sign-up needed.",
        "lead": "Your node is under attack. It fires by itself: you steer. Clear each wave of junk packets before they get past you, and survive the 51% attack.",
        "tile": "Shoot down waves of junk packets and beat the 51% attack.",
        "aria": "Node Guard game. Steer the node with the left and right arrow keys, the mouse or a finger. It fires by itself.",
        "how": ["Steer with the mouse, by dragging a finger anywhere on the game, or with the <kbd>←</kbd> <kbd>→</kbd> keys. The node fires by itself.",
                "You lose a life when a packet hits you, shoots you, or gets past you. You have three.",
                "Drops: <strong>W</strong> upgrades your shot to double, then triple. <strong>S</strong> is a shield. <strong>F</strong> is a fork that hits everything on screen. A heart gives a life back.",
                "Each wave is bigger and faster. Orange rigs take many hits but usually drop something.",
                "Every fifth wave is a 51% attack: a boss that fires in threes and calls for help when it is hurt."],
        "tip": "Deal with whatever is lowest first. A packet that slips past costs a life even if it never touches you.",
    },
    {
        "slug": "hash-hunt", "id": "hunt", "name": "Hash Hunt",
        "title": "Hash Hunt: free mining reaction game | Monzero",
        "description": "Play Hash Hunt free in your browser: spot the hash with the most zeros at the front before the timer runs out. A fast reaction game about how mining works.",
        "lead": "Miners win a block by finding a hash that starts with enough zeros. Here you do it by eye: twelve hashes, one winner, and a timer that keeps getting shorter.",
        "tile": "Spot the hash with the most leading zeros before time runs out.",
        "aria": "Hash Hunt game. Twelve hashes are shown in a grid. Choose the one with the most zeros at the front, by tapping it or with the arrow keys and Space.",
        "how": ["Twelve hashes appear. Tap the one with the <strong>most zeros at the front</strong>. Zeros further along do not count.",
                "With a keyboard, move with the arrow keys and pick with <kbd>Space</kbd>.",
                "The faster you pick, the more you score. Every 4 right in a row raise your multiplier, up to ×5.",
                "A wrong pick or running out of time costs a life. You have three.",
                "Every few levels the winning hash needs one more zero and the look-alikes get closer."],
        "tip": "Do not read the hashes. Scan the left edge of each box for the longest run of zeros.",
    },
]

PAGE = """<!doctype html>
<html lang="en">
<head>
  <meta charset="utf-8">
  <meta name="viewport" content="width=device-width, initial-scale=1">
  <meta name="theme-color" content="#0b1118">
  <meta name="description" content="{description}">
  <title>{title}</title>
  <link rel="stylesheet" href="/site-nav.css?v=20261026-brand">
  <link rel="stylesheet" href="/games/games.css?v={rev}">
  <link rel="stylesheet" href="/games/arcade/arcade.css?v={rev}">
<link rel="stylesheet" href="/theme-switch.css?v=20261117c">
<script defer src="/theme-switch.js?v=20261117c"></script>
<script type="application/ld+json">{jsonld}</script>
</head>
<body data-page="games">
  <a class="skip" href="#main">Skip to the game</a>
  <header class="site-header"></header>
  <main id="main" class="games arcade">
    <div class="arcade-layout">
      <div class="arcade-head">
        <p class="crumb"><a href="/games/">Games</a> › Monzero Arcade</p>
        <h1>{name}</h1>
        <p class="lead">{lead}</p>
      </div>
      <div class="arcade-play">
        <div class="arcade-stage">
          <canvas id="arcade-canvas" width="480" height="720" tabindex="0" role="application" aria-label="{aria}">This game needs a browser that can draw on a canvas.</canvas>
        </div>
        <div class="arcade-bar">
          <button id="arcade-pause" type="button" disabled>Pause</button>
          <button id="arcade-sound" type="button" aria-pressed="true">Sound: on</button>
          <button id="arcade-share" type="button" hidden>Share score</button>
        </div>
        <p id="arcade-status" class="arcade-sr" role="status" aria-live="polite"></p>
        <noscript><p class="muted">This game needs JavaScript turned on.</p></noscript>
      </div>
      <div class="arcade-info">
        <section>
          <h2>How to play</h2>
          <ul>
{how}
            <li><kbd>P</kbd> pauses and <kbd>M</kbd> turns the sound on or off.</li>
          </ul>
          <p class="muted small"><strong>Tip:</strong> {tip}</p>
        </section>
        <section class="arcade-more">
          <h2>More arcade games</h2>
{more}
          <a href="/games/"><strong>All games</strong></a>
        </section>
        <p class="muted small">It is only a game: there is nothing to win, buy or pay, and it does not mine or touch a wallet. Your best score is kept in this browser only.</p>
      </div>
    </div>
  </main>
  <footer class="footer wrap"><a class="brand" href="/"><img class="brand-mark brand-coin" src="/assets/monzero-emblem-20261026-96.webp" alt="" width="32" height="32"> MONZERO</a><p>Experimental, community-run development.</p><a href="#main">Back to top ↑</a></footer>
  <script src="/site-nav.js?v=20261205-ref" defer></script>
  <script src="/games/arcade/arcade.js?v={rev}" defer></script>
  <script src="/games/arcade/{id}.js?v={rev}" defer></script>
</body>
</html>
"""


def page(game):
    url = f"https://monzero.org/games/{game['slug']}/"
    jsonld = json.dumps({
        "@context": "https://schema.org", "@type": "VideoGame", "name": game["name"], "url": url,
        "description": game["description"], "image": f"https://monzero.org/games/arcade/{game['id']}-{SHOT}.webp",
        "genre": "Arcade", "gamePlatform": "Web browser", "applicationCategory": "Game", "operatingSystem": "Any",
        "inLanguage": "en", "isAccessibleForFree": True, "offers": {"@type": "Offer", "price": "0", "priceCurrency": "USD"},
        "publisher": {"@type": "Organization", "name": "Monzero", "url": "https://monzero.org/"},
    }, ensure_ascii=False).replace("</", "<\\/")
    more = "\n".join(f'          <a href="/games/{g["slug"]}/"><strong>{g["name"]}</strong><br><span class="muted small">{g["tile"]}</span></a>'
                     for g in GAMES if g is not game)
    how = "\n".join(f"            <li>{line}</li>" for line in game["how"])
    a = lambda v: html.escape(v, quote=True)
    return PAGE.format(description=a(game["description"]), title=a(game["title"]), rev=REV, jsonld=jsonld, name=a(game["name"]),
                       lead=a(game["lead"]), aria=a(game["aria"]), how=how, tip=a(game["tip"]), more=more, id=game["id"])


def main():
    for game in GAMES:
        out = WEBSITE / "games" / game["slug"] / "index.html"
        out.parent.mkdir(parents=True, exist_ok=True)
        out.write_text(page(game), encoding="utf-8")
        print("wrote", out.relative_to(WEBSITE).as_posix())


if __name__ == "__main__":
    main()
