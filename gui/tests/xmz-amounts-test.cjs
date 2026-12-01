// XMZ amounts in the wallet pages: payment-request URI amount, 11 decimals everywhere, fiat price
// source and address hints (js/Utils.js plus checks of the page sources).
// Run: node gui/tests/xmz-amounts-test.cjs
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const vm = require('node:vm');
const gui = path.join(__dirname, '..');
const src = (f) => fs.readFileSync(path.join(gui, f), 'utf8');
const U = vm.createContext({});
vm.runInContext(src('js/Utils.js').replace(/^\.pragma library\r?\n/, ''), U);
let n = 0; const t = (name, f) => { f(); n++ };

// Port of core cryptonote::parse_amount (cryptonote_format_utils.cpp) with XMZ's 11 decimals
// (cryptonote_config.h CRYPTONOTE_DISPLAY_DECIMAL_POINT); null where the core returns false.
// Wallet::make_uri parses the amount it is given with this, and leaves tx_amount out on 0/failure.
const DP = Number(/#define CRYPTONOTE_DISPLAY_DECIMAL_POINT\s+(\d+)/.exec(
  fs.readFileSync(path.join(gui, '../core/src/cryptonote_config.h'), 'utf8'))[1]);
function parseAmount(s) {
  s = String(s).trim();
  const p = s.indexOf('.');
  let frac = 0;
  if (p >= 0) {
    frac = s.length - p - 1;
    while (DP < frac && s.endsWith('0')) { s = s.slice(0, -1); frac--; }
    if (DP < frac) return null;
    s = s.slice(0, p) + s.slice(p + 1);
  }
  if (s === '') return null;
  if (frac < DP) s += '0'.repeat(DP - frac);
  if (!/^\d+$/.test(s)) return null;
  const v = BigInt(s);
  return v > 0xffffffffffffffffn ? null : v;
}
// What the URI gets: tx_amount in atoms, or none
const uriAtoms = (amountArg) => { const a = parseAmount(amountArg); return a ? a : null };

t('the core has 11 decimals', () => assert.equal(DP, 11));

t('payment request: 0.001 / 5 / 12.34567 XMZ give the right tx_amount', () => {
  assert.equal(uriAtoms(U.uriAmountText('0.001')), 100000000n);          // 0.001 XMZ
  assert.equal(uriAtoms(U.uriAmountText('5')), 500000000000n);           // 5 XMZ
  assert.equal(uriAtoms(U.uriAmountText('12.34567')), 1234567000000n);   // 12.34567 XMZ
  assert.equal(uriAtoms(U.uriAmountText('.5')), 50000000000n);
  assert.equal(uriAtoms(U.uriAmountText('0,25')), 25000000000n);
  assert.equal(uriAtoms(U.uriAmountText('0.00000000001')), 1n);
  assert.equal(U.uriAmountText(''), '');
  assert.equal(U.uriAmountText('0.000000000001'), '', '12 decimals is not an XMZ amount');
  assert.equal(U.uriAmountText('1e3'), '');
});

t('the old Receive path (atoms passed as the XMZ text) was wrong, as the review found', () => {
  // QML turned walletManager.amountFromString(text) (atoms, a number) into a string for make_uri
  const oldArg = (xmz) => String(Number(parseAmount(xmz)));
  assert.equal(uriAtoms(oldArg('0.001')), 10000000000000000000n, '0.001 XMZ became 100,000,000 XMZ');
  assert.equal(uriAtoms(oldArg('5')), null, '5 XMZ: amount dropped');
  assert.equal(uriAtoms(oldArg('12.34567')), null, '12.34567 XMZ: amount dropped');
});

t('Receive.qml passes the XMZ text to make_uri, as Merchant.qml does', () => {
  const r = src('pages/Receive.qml');
  const fn = /function generateQRCodeString\(\) \{[\s\S]*?\n    \}/.exec(r)[0];
  assert.ok(!/amountFromString/.test(fn), 'no atoms into make_uri');
  assert.match(fn, /make_uri\(appWindow\.current_address,\s*Utils\.uriAmountText\(amountToReceiveXMZ\.text\)/);
  assert.match(src('pages/merchant/Merchant.qml'), /make_uri\(appWindow\.current_address, amountToReceive\.text\)/);
});

t('XMZ amount fields accept 11 decimals and refuse a 12th', () => {
  const files = ['pages/Transfer.qml', 'pages/Receive.qml', 'pages/TxKey.qml', 'pages/merchant/Merchant.qml'];
  for (const f of files) {
    const s = src(f);
    assert.ok(!/\\d\{1,12\}/.test(s), f + ' still allows 12 decimals');
  }
  for (const f of files.slice(0, 3)) {
    const re = new RegExp(/regExp: \/(\^\\s\*\(\\d\{1,8\}\)\?\(\[\\\.,\]\\d\{1,11\}\)\?\\s\*\$)\//.exec(src(f))[1]);
    assert.ok(re.test('1.00000000001'), f);
    assert.ok(!re.test('1.000000000019'), f + ': 12 decimals made the amount 0 in the core');
    assert.equal(parseAmount('1.000000000019'), null);
  }
  assert.match(src('pages/Receive.qml'), /placeholderText: "0\.00000000000"/);
  assert.ok(!/toFixed\(12\)/.test(src('main.qml') + src('pages/History.qml')));
});

t('History shows the wallet\'s exact amount text, not a rounded double', () => {
  const h = src('pages/History.qml');
  assert.match(h, /TransactionDisplayAmountRole/);
  assert.match(h, /var displayAmount = Utils\.removeTrailingZeros\(amountText\) \+ " XMZ"/);
  // the review's example: 99999.12345678901 XMZ (core display string) stays exact
  assert.equal(U.removeTrailingZeros('99999.12345678901'), '99999.12345678901');
  assert.equal(U.removeTrailingZeros('20.00000000000'), '20');
});

t('fiat -> XMZ gives at most 11 decimals that the core can parse', () => {
  for (const [fiat, price] of [[1, 0.000623], [12.5, 0.000758], [0.01, 0.00122], [1000, 0.0004], [3, 0.0007]]) {
    const x = U.xmzForFiat(fiat, price);
    assert.ok(parseAmount(x) !== null, fiat + ' at ' + price + ' -> ' + x);
    assert.ok(!/\.\d{12}/.test(x));
    assert.ok(Math.abs(Number(x) - fiat / price) < 1e-6);
  }
  assert.equal(U.xmzForFiat(1, 0), ''); assert.equal(U.xmzForFiat('x', 1), ''); assert.equal(U.xmzForFiat(1, -2), '');
});

t('price comes from monzero.org/markets/xmz.php only; stale or odd answers are refused', () => {
  // shape of a real answer read 2026-12-01
  const live = { updated: '2026-12-01T10:16:12+00:00', pair: 'XMZ/USDT', last: 0.000623, bid: 0.000623, ask: 0.000758, stale: false, ageSeconds: 30 };
  assert.deepEqual(JSON.parse(JSON.stringify(U.xmzPriceFromMarkets(live))), { price: 0.000623 });
  assert.ok(U.xmzPriceFromMarkets({ ...live, stale: true }).error);
  assert.ok(U.xmzPriceFromMarkets({ ...live, pair: 'XMR/USDT' }).error);
  assert.ok(U.xmzPriceFromMarkets({ ...live, last: 0 }).error);
  assert.ok(U.xmzPriceFromMarkets({ ...live, last: '0.1' }).error);
  assert.ok(U.xmzPriceFromMarkets({ error: 'The exchange could not be reached' }).error);
  assert.ok(U.xmzPriceFromMarkets(null).error);
  const m = src('main.qml');
  assert.match(m, /"monzero": \{\s*"xmrusd": "https:\/\/monzero\.org\/markets\/xmz\.php"\s*\}/);
  for (const gone of ['kraken.com', 'coingecko.com', 'cryptocompare.com', 'ids=monero', 'xmreur'])
    assert.ok(!m.includes(gone), 'main.qml still has ' + gone);
  assert.match(m, /property bool fiatPriceEnabled: false/, 'still off by default');
  assert.match(m, /property string fiatPriceProvider: "monzero"/);
  assert.ok(!src('pages/settings/SettingsLayout.qml').includes('xmreur'), 'no EUR choice');
});

t('address hints start as the core makes addresses on each network', () => {
  assert.equal(U.addressStartHint(0), 'F..');
  assert.equal(U.addressStartHint(1), 'K..');
  assert.equal(U.addressStartHint(2), 'Nu.. / P..');
  assert.ok(!src('pages/Sign.qml').includes('44AFF'), 'no Monero example address');
});

t('a wallet that a synced node gives no blocks is reported after two refreshes', () => {
  // review case: testnet wallet at height 512 on the mainnet node (42463): pull_blocks fails every 10 s
  let c = 0, last = -1;
  const step = (h, target, daemonSynced = true) => { c = U.stalledRefreshCount(c, daemonSynced, h >= target, last, h); last = h; return c };
  assert.equal(step(512, 42463), 0, 'first refresh: nothing to compare yet');
  assert.equal(step(512, 42463), 1);
  assert.equal(step(512, 42464), 2, 'stalled (main.qml shows it at 2)');
  assert.equal(step(42464, 42464), 0, 'synced again clears it');
  // normal: a block found between the refresh and the height check, then picked up
  c = 0; last = -1;
  step(1000, 1000); assert.equal(step(1000, 1001), 1); assert.equal(step(1001, 1001), 0);
  // a long first sync makes progress every refresh
  c = 0; last = -1;
  for (const h of [10, 5000, 12000, 30000]) assert.equal(step(h, 42463), 0);
  // the node itself still syncing is not the wallet's fault
  c = 0; last = -1; step(100, 42463, false); assert.equal(step(100, 42463, false), 0);
  assert.match(src('main.qml'), /readonly property bool walletSyncStalled: walletStalledRefreshes >= 2/);
});

console.log('xmz-amounts: ' + n + ' passed');
