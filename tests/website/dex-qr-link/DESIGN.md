# DEX page on a computer <-> Monzero Wallet app on a phone ("monzero-dex-link/1")

Goal: monzero.org/dex in a DESKTOP browser uses the Monzero Wallet app (Cake fork, `org.monzero.app`) on the
user's phone exactly like the phone's own browser does over the loopback link (`DexBridge`, "bridge 2"):
balances, offers, take = ASK the app, the app confirms every swap with one confirmation + PIN, status shown
on the page. The page never holds a key and pays nothing.

## Pieces

| side | file | job |
|---|---|---|
| page | `website/dex/dex-link-remote.js` | session, crypto (WebCrypto only), mail transport |
| page | `website/dex/dex-trade.js` | "Connect Monzero Wallet (phone)" on desktop, QR / code / status, `api()` over the link |
| page | `website/dex/qrcode-generator-2.0.4.js` | QR drawing; npm `qrcode-generator` 2.0.4 (MIT) `dist/qrcode.js`, byte-identical to the tarball whose sha512 is in the web wallet's lockfile |
| site | `website/dex/mail.php` | same-origin proxy to ONE relay's `/v1/mail` (CSP `connect-src 'self'`), rate limits |
| app | `DexLink.java` | QR parsing + checks, keys, seal/open, replay window (Bouncy Castle X25519/HKDF, javax AES-GCM) |
| app | `DexRemote.java` | the link's own thread: hello, polling, answering, status pushes, time limits |
| app | `DexBridge.java` | `scan()`, pairing card (remote), `request()` = the SAME `respond()` as loopback, disconnect |
| app | `dex_swap_page.dart` | "Connect a computer (scan its code)" (Cake's scanner), code card, "Disconnect the computer" |

Relays are unchanged (works with the live v1.3.11 relays): mail is kept 2 h, 2048 letters per box, 48 B..512 KB
per letter, 120 writes/min per address, reads open.

## Protocol

QR text: `monzero-dex-link:1?o=<origin>&r=<relay>&s=<sid 16B b64url>&k=<page X25519 pub>&p=<secret 32B>&e=<unix expiry>`
(page: expiry = now + 180 s).

- Mailboxes: `toApp = SHA256(L|01|sid|secret)`, `toPage = SHA256(L|02|sid|secret)`, `L = "monzero-dex-link/1"`.
  Only who saw the QR can find them.
- Keys: `shared = X25519(app, page)` (all-zero refused); `okm = HKDF-SHA256(ikm=shared, salt=secret,
  info = L|sid|pagePub|appPub|u16 len|origin|u16 len|relay|u64 expiry, 68)`; `pageToApp = okm[0:32]`,
  `appToPage = okm[32:64]`, code = `u32(okm[64:68]) mod 10^6`, six digits. Origin, relay and expiry are in the
  transcript: a QR edited in any field gives other keys.
- Letter: `01 | kind | seq u64 | [appPub, kind 1 only] | AES-256-GCM(key, nonce = 000000|kind|seq, aad = header|sid)`.
  Kind 1 = the app's hello (seq 0), 2 = page->app, 3 = app->page (seq >= 1). Short JSON is space-padded to the
  relay's 48-byte minimum. Each direction has its own key and counter, so a nonce is never reused.
- Replay: each side accepts a seq once, and none more than 64 behind the newest.
- Messages (JSON): app `hello`, `pair` accepted/refused, `status` (pushed when changed, at most every 4 s,
  heartbeat 60 s), `res {id, status, body}`, `bye`; page `req {id, method, path, body}`, `ping` (2 min), `bye`.
  The page's `/v1/status` reads the last pushed status: polling costs no relay writes.

Vectors made with Python `cryptography` (`tests/website/gen_dex_qr_link_vectors.py` ->
`dex_qr_link_vectors.json`, copied to the app's `src/test/resources`) are checked byte for byte by both sides.

## Flow

1. Desktop page: "Connect Monzero Wallet (phone)" -> `mail.php?what=relay` -> QR, "Waiting for the scan" + countdown.
2. App: Swap -> "Use with the DEX web page" on -> "Connect a computer (scan its code)" -> Cake's scanner.
   The app refuses: not a link code; an origin other than `https://monzero.org` / `https://www.monzero.org`
   (local pages only in test/debug builds, as for loopback); a relay it does not use itself; expired (60 s grace)
   or more than 15 min ahead; a code already used (session ids kept on disk for their lifetime); a second
   request while one waits or a computer is connected.
3. App posts its hello; both screens show the same code. App card: "The DEX page on your computer asks to
   connect", Connect (+ PIN) or Refuse. The page refuses everything until accepted.
4. Connected: page requests go to `DexBridge.respond()` with the same rules as loopback: read, ask for a take
   (the user answers in the app, which shows terms from its own checked offer, then PIN), stop waiting, give up an
   unlocked trade, switch auto-approve OFF. Never: approve, pay, name an address, post offers, auto-approve on,
   keys. `/v1/hello` and `/v1/pair` are not answered over the link.
5. Ends: Disconnect in the app or on the page (bye), link switch off, not accepted in 3 min, page silent 6 min,
   app silent 3 min (page), 12 h. Nothing of a session is stored except used session ids; an app restart ends it.

## Threats and limits

- Relay / site proxy: sees two random mailbox ids, sizes and timing; can drop or delay (link fails), cannot read,
  forge, replay or reorder into effect.
- Someone who photographs the QR: can answer first; the page then shows THEIR code, the user's app another one
  (the card says to refuse then), and a second distinct answer cancels the session on the page ("conflict").
  The page holds nothing worth stealing; a fake "app" can only show fake numbers on the page.
- A phishing site can show a QR naming `o=https://monzero.org` and run the same protocol (the relays answer any
  site): the app cannot see the computer's address bar. What protects funds is the same as for any page: the page
  can only ASK; terms come from the app's own checked offers; each swap needs the user's confirmation + PIN; the app
  card names the origin and says to compare the code. Not solvable without server attestation (and even then an
  attacker can run his own client).
- Relay write budget: all pages write through the site's one address: per visitor 20 writes/min, site 100/min
  per relay (relay allows 120). Pages write only on user actions and a ping every 2 min (~100+ concurrent desktop
  users before the budget matters). Reads: 90/min per visitor via the site.
- Browsers: WebCrypto X25519 (Chrome/Edge 133+, Firefox 130+, Safari 17+); older ones are told to update.
