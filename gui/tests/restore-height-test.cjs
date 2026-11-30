// Restore height from a date (js/Wizard.js getApproximateBlockchainHeight, js/Utils.js
// parseDateStringOrRestoreHeightAsInteger). The wallet scans only from the restore height on, so a
// height ABOVE the block that paid the wallet hides those coins (balance 0 after a restore).
// Real first blocks below were read from a synced main-network node on 2026-11-30.
// Run: node tests/restore-height-test.cjs
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const vm = require('node:vm');
const load = (f) => fs.readFileSync(path.join(__dirname, '../js', f), 'utf8').replace(/^\.pragma library\r?\n/, '');
const W = vm.createContext({});
vm.runInContext(load('Wizard.js'), W);
let net = 'Mainnet';
const U = vm.createContext({ Wizard: W, Utils: { netTypeToString: () => net } });
vm.runInContext(load('Utils.js'), U);
let n = 0; const t = (name, f) => { f(); n++ };
const real = { // date -> first main-network block at 00:00 UTC that day
  '2026-08-25': 1, '2026-09-01': 1043, '2026-10-01': 1917, '2026-10-15': 7957,
  '2026-11-01': 20646, '2026-11-15': 30754, '2026-11-20': 34366, '2026-11-28': 40045,
};
const tip = 42054; // 2026-11-30 19:53 UTC
t('never above the real height for any date with known blocks', () => {
  for (const [d, h] of Object.entries(real)) {
    const est = W.getApproximateBlockchainHeight(d, 'Mainnet');
    assert.ok(est <= h, `${d}: ${est} > ${h}`);
  }
});
t('today and tomorrow stay below the tip', () => {
  assert.ok(W.getApproximateBlockchainHeight('2026-11-30', 'Mainnet') < tip);
  assert.ok(W.getApproximateBlockchainHeight('2026-12-01', 'Mainnet') < tip);
});
t('useful: a late-November date skips most of the chain', () => {
  assert.ok(W.getApproximateBlockchainHeight('2026-11-28', 'Mainnet') > 25000);
});
t('the old Monero formula is gone (it gave ~3.7 million for 2026)', () => {
  for (const d of ['2026-10-01', '2027-06-30', '2030-01-01'])
    assert.ok(W.getApproximateBlockchainHeight(d, 'Mainnet') < 1500000, d);
});
t('before genesis, bad input and test networks scan everything', () => {
  assert.equal(W.getApproximateBlockchainHeight('2026-08-25', 'Mainnet'), 0);
  assert.equal(W.getApproximateBlockchainHeight('2016-03-23', 'Mainnet'), 0);
  assert.equal(W.getApproximateBlockchainHeight('not a date', 'Mainnet'), 0);
  assert.equal(W.getApproximateBlockchainHeight('2026-11-20', 'Testnet'), 0);
  assert.equal(W.getApproximateBlockchainHeight('2026-11-20', 'Stagenet'), 0);
});
t('Utils: dates, typed heights and 8-digit dates', () => {
  net = 'Mainnet';
  assert.equal(U.parseDateStringOrRestoreHeightAsInteger('2026-11-20'), W.getApproximateBlockchainHeight('2026-11-20', 'Mainnet'));
  // 20261120 used to be read as block 20,261,120 (years were only accepted up to 2025)
  assert.equal(U.parseDateStringOrRestoreHeightAsInteger('20261120'), W.getApproximateBlockchainHeight('2026-11-20', 'Mainnet'));
  assert.equal(U.parseDateStringOrRestoreHeightAsInteger('41000'), 41000);
  net = 'Testnet';
  assert.equal(U.parseDateStringOrRestoreHeightAsInteger('2026-11-20'), 0);
});
console.log(`restore-height-test: ${n} passed`);
