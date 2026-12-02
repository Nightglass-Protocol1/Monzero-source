// Monzero advent calendar page: doors by the UTC date (the server's day when it answers), a tip
// behind each door, today's door links to the bot, where the prize is drawn. No secrets here.
{
const TIPS = [
  ['Welcome to Monzero', 'Monzero is private digital cash that you can mine on an ordinary computer. Its RandomX mining is built for CPUs, so a laptop can take part.', 'Open the Mining page and run the miner for an hour.', '/mining/'],
  ['Your seed words are your wallet', 'The 25 words restore your whole wallet. Never type them into a website and never send them to anyone: no admin, moderator or support person will ever ask for them.', 'Check that your paper backup is still readable and in a safe place.'],
  ['A block every two minutes', 'Monzero aims for one block every 120 seconds, and the difficulty adjusts after every block, so the chain keeps its pace when miners come and go.', 'Watch the newest blocks arrive in the block explorer.', '/explorer/'],
  ['Eleven decimal places', 'One XMZ splits into 100,000,000,000 atomic units, so even tiny payments and prizes are exact.', 'Find the smallest amount in your wallet history.'],
  ['A new address for everyone', 'Subaddresses let you give each person or shop its own receive address. Everything lands in the same wallet, and outsiders cannot link the addresses together.', 'Create a fresh subaddress on your wallet’s Receive page.'],
  ['Mine with the pool', 'The Monzero pool shares rewards between miners (PPLNS, 1% fee) and pays out once you have earned 1 XMZ.', 'Look up your own miner on the pool page.', 'https://pool.monzero.org/'],
  ['Run your own node', 'With your own node your wallet checks the chain itself and trusts nobody, and every node makes the network stronger.', 'Switch the desktop wallet to a local node in Settings.'],
  ['Swaps nobody can run off with', 'On the Monzero DEX both sides lock their coins in a swap. Either both get paid, or both get their coins back: nobody, including Monzero, can take them.', 'Read how a swap works, step by step.', '/swaps/'],
  ['Restore from a date', 'When you restore a wallet, giving the date you made it lets the wallet skip older blocks and sync much faster.', 'Write the month you made your wallet next to your seed words.'],
  ['Your view key', 'A view key lets someone see the payments coming into a wallet but never spend them. Handy for an accountant or a shared fund. The spend key stays secret.', 'Find both keys in your wallet’s settings, and keep the spend key private.'],
  ['Prove a payment', 'Paid someone and they say nothing arrived? The transaction key proves your payment without giving away anything else.', 'Find the "Prove payment" option in your wallet history.'],
  ['Download from monzero.org only', 'Fake wallets are a common trick. Get Monzero from monzero.org/download and compare the SHA-256 checksum before you run it.', 'Check the checksum of the wallet you use now.', '/download/'],
  ['Pool alerts in Telegram', 'The Monzero bot can tell you when a rig stops or its hashrate drops: send it /watch with your mining address.', 'Send /watch YOUR-ADDRESS to the Monzero bot.'],
  ['Monzero on your phone', 'The Monzero Wallet beta for Android holds your XMZ and other coins and can swap them on the DEX.', 'Find the beta on the download page.', '/download/'],
  ['Other coins on your desktop', 'The desktop wallet’s Wallets page shows your other coins next to your XMZ, kept by the bundled Monzero Wallet app.', 'Open the Wallets page in the desktop wallet.'],
  ['Huge pages, faster mining', 'RandomX runs noticeably faster with huge pages. XMRig tells you at start-up whether it got them.', 'Look for "huge pages" in your miner’s first lines.'],
  ['Private by default', 'Amounts, senders and receivers are hidden on the Monzero chain, as on Monero. Anyone can check the blocks, nobody can read your payments.', 'Open any transaction in the explorer and see what it does not show.', '/explorer/'],
  ['Ask for a payment', 'The payment request page makes a link and QR code with your address and the amount, ready to send.', 'Make a request for 1 XMZ and look at the QR code.', '/payments/request/'],
  ['What would my CPU earn?', 'The mining calculator estimates daily XMZ from your hashrate and the network’s difficulty right now.', 'Put in your hashrate and compare.', '/mining/calculator/'],
  ['Admins never message you first', 'Someone writing to you as "support" is a scammer. Real help happens in the open group, and nobody needs your seed words to help.', 'Report fake support accounts to the group admins.'],
  ['Is everything running?', 'The service status page shows the public node, pool, faucet and the other services, checked every minute.', 'Bookmark the status page.', '/status/'],
  ['Two backups, two places', 'One paper copy can burn or get lost. Keep two copies of your seed words in two different places.', 'Make the second copy today.'],
  ['Take part of an offer', 'DEX offers can be partly filled: take just the amount you want, and the rest stays on offer for others.', 'Have a look at the open offers.', '/dex/'],
  ['Happy Christmas!', 'Thank you for mining, trading, testing and telling friends about Monzero this year. Christmas Eve has the biggest prize pot of the calendar.', 'Open today’s door and share the calendar with a friend.'],
];
const PRIZES = [[5, 450], [10, 300], [25, 150], [50, 70], [100, 25], [250, 5]];
const EVE = [[10, 400], [25, 300], [50, 180], [100, 80], [250, 30], [1000, 10]];
// The order the doors hang in on the board
const ORDER = [7, 15, 2, 21, 11, 18, 4, 23, 13, 1, 9, 16, 20, 6, 24, 12, 3, 17, 10, 22, 5, 14, 19, 8];

const $ = id => document.getElementById(id);
let state = { running: false, days: [], bot: 'Monzero_bot' };
let today = 0, selected = 0;

function utcToday(now) {
  const d = new Date(now);
  return d.getUTCMonth() === 11 && d.getUTCDate() <= 24 ? d.getUTCDate() : 0;
}
function dayInfo(day) { return (state.days || []).find(d => d.day === day) || null; }
function fmt(n) { return Number(n).toLocaleString('en-GB'); }

function renderOdds() {
  const pct = (t, x) => { const w = t.find(p => p[0] === x); return w ? (w[1] / t.reduce((s, p) => s + p[1], 0) * 100).toFixed(1).replace('.0', '') + '%' : '–'; };
  const amounts = [...new Set([...PRIZES, ...EVE].map(p => p[0]))].sort((a, b) => a - b);
  $('odds').innerHTML = amounts.map(x => `<tr><td>${fmt(x)} XMZ</td><td>${pct(PRIZES, x)}</td><td>${pct(EVE, x)}</td></tr>`).join('');
}

function renderDoors() {
  $('doors').innerHTML = ORDER.map(day => {
    const cls = day === today ? 'today' : day < today ? 'open' : '';
    const locked = today === 0 ? new Date().getUTCMonth() !== 11 || new Date().getUTCDate() < day : day > today;
    const label = locked ? `Door ${day}, opens on ${day} December` : day === today ? `Door ${day}, today` : `Door ${day}`;
    return `<li><button class="adv-door ${cls}" type="button" data-day="${day}" aria-label="${label}" aria-pressed="${day === selected}"${locked ? ' disabled' : ''}><span>${day}</span></button></li>`;
  }).join('');
}

function renderToday() {
  const info = dayInfo(today);
  $('todayDoor').textContent = today ? String(today) : '–';
  $('todayLeft').textContent = info && info.given !== undefined ? fmt(Math.max(0, info.budget - info.given)) : '–';
  $('todayWinners').textContent = info && info.winners !== undefined ? fmt(info.winners) : '–';
}

function show(day) {
  selected = day;
  const [title, body, tryIt, link] = TIPS[day - 1];
  $('detailDay').textContent = `Door ${day}` + (day === today ? ' · today' : '');
  $('detailTitle').textContent = title;
  $('detailBody').textContent = body;
  const t = $('detailTry');
  t.hidden = false;
  t.textContent = 'Try it: ' + tryIt + ' ';
  if (link) { const a = document.createElement('a'); a.href = link; a.textContent = link.startsWith('http') ? link.replace(/^https?:\/\//, '') : 'monzero.org' + link; t.append(a); }
  const info = dayInfo(day);
  const claimable = state.running && day === today && info && info.budget > 0;
  $('claim').hidden = !claimable;
  $('notRunning').hidden = state.running || day !== today;
  if (claimable) {
    const bot = /^[A-Za-z0-9_]{5,32}$/.test(state.bot || '') ? state.bot : 'Monzero_bot';
    $('claimLink').href = `https://t.me/${bot}?start=adv-${day}`;
    $('claimLink').textContent = info.given >= info.budget ? 'Today’s prizes are gone: see you tomorrow' : 'Open today’s prize in Telegram';
  }
  renderDoors();
}

function drawScene() {
  const seed = { s: 4242 };
  const rnd = () => (seed.s = seed.s * 16807 % 2147483647) / 2147483647;
  const NS = 'http://www.w3.org/2000/svg';
  const stars = $('stars'), flakes = $('flakes'), tree = $('tree');
  for (let i = 0; i < 70; i++) {
    const c = document.createElementNS(NS, 'circle');
    c.setAttribute('cx', (rnd() * 1200).toFixed(1)); c.setAttribute('cy', (rnd() * 300).toFixed(1));
    c.setAttribute('r', (0.6 + rnd() * 1.4).toFixed(2)); c.setAttribute('opacity', (0.35 + rnd() * 0.6).toFixed(2));
    stars.append(c);
  }
  // A tree of stacked hexagon blocks (a chain of blocks), cyan with a gold star
  const rows = [1, 2, 3, 4, 5];
  rows.forEach((n, r) => {
    for (let i = 0; i < n; i++) {
      const u = document.createElementNS(NS, 'use');
      u.setAttribute('href', '#hex');
      u.setAttribute('x', String((i - (n - 1) / 2) * 26)); u.setAttribute('y', String(-150 + r * 24));
      u.setAttribute('fill', (i + r) % 3 === 0 ? '#3fdfe8' : (i + r) % 3 === 1 ? '#2a8a92' : '#1f6b73');
      tree.append(u);
    }
  });
  const trunk = document.createElementNS(NS, 'rect');
  trunk.setAttribute('x', '-9'); trunk.setAttribute('y', '-28'); trunk.setAttribute('width', '18'); trunk.setAttribute('height', '30'); trunk.setAttribute('fill', '#5b3a2a');
  tree.append(trunk);
  const star = document.createElementNS(NS, 'path');
  star.setAttribute('d', 'M0 -190 L6 -177 L20 -176 L9 -167 L13 -153 L0 -161 L-13 -153 L-9 -167 L-20 -176 L-6 -177Z');
  star.setAttribute('fill', '#f2c14e');
  tree.append(star);
  for (let i = 0; i < 46; i++) {
    const c = document.createElementNS(NS, 'circle');
    c.setAttribute('cx', (rnd() * 1200).toFixed(1)); c.setAttribute('cy', (rnd() * 40 - 30).toFixed(1));
    c.setAttribute('r', (1 + rnd() * 2.2).toFixed(2)); c.setAttribute('opacity', (0.5 + rnd() * 0.5).toFixed(2));
    c.setAttribute('class', 'adv-flake');
    c.style.animationDuration = (9 + rnd() * 12).toFixed(1) + 's';
    c.style.animationDelay = (-rnd() * 20).toFixed(1) + 's';
    flakes.append(c);
  }
}

async function load() {
  try {
    const r = await fetch('state.php', { cache: 'no-store' });
    if (r.ok) state = Object.assign(state, await r.json());
  } catch (e) { /* the page works without it: no prize numbers, doors by this device's clock */ }
  today = state.today !== undefined && state.year ? state.today : utcToday(Date.now());
  renderToday();
  show(selected || today || Math.min(24, Math.max(1, utcToday(Date.now()) || 1)));
}

try { drawScene(); } catch (e) { /* the doors do not depend on the scene */ }
renderOdds();
today = utcToday(Date.now());
renderToday();
renderDoors();
$('doors').addEventListener('click', e => {
  const b = e.target.closest('button[data-day]');
  if (b && !b.disabled) show(Number(b.dataset.day));
});
load();
setInterval(load, 60000);
}
