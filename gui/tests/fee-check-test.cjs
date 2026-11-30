// Checks of the confirmation dialog's high-fee rule (js/FeeCheck.js). Run: node gui/tests/fee-check-test.cjs
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const vm = require('node:vm');
const X = vm.createContext({});
vm.runInContext(fs.readFileSync(path.join(__dirname, '../js/FeeCheck.js'), 'utf8').replace(/^\.pragma library\r?\n/, ''), X);
let n = 0; const t = (name, f) => { f(); n++ }
// real mainnet fees (2026-11-30 scan): Automatic 1 input 0.008968, 2 inputs 0.012945,
// 16-output pool payment 0.0754, "Fast" 2 inputs 0.209, "Fastest" 1 input 1.824 / 2 inputs 2.6424
t('normal payments are not flagged (old rule flagged 0.012945)', () => {
  assert.equal(X.check('0.008968', '5').high, false)
  assert.equal(X.check('0.012945', '1').high, false)
  assert.equal(X.check('0.0754', '1000').high, false)
})
t('a Fastest fee about equal to the amount is flagged with its share', () => {
  const r = X.check('1.824', '2')
  assert.equal(r.high, true); assert.equal(r.percent, 91.2)
  assert.equal(X.check('2.6424', '2.5').percent, 105.7)
})
t('a large absolute fee is flagged even on a large amount or send-all', () => {
  assert.equal(X.check('2.6424', '5000').high, true)
  const all = X.check('0.3', '(all)'); assert.equal(all.high, true); assert.equal(all.percent, -1)
  assert.equal(X.check('0.209', '(all)').high, false)
})
t('10% of a small amount is flagged', () => {
  assert.equal(X.check('0.012945', '0.1').high, true)
  assert.equal(X.check('0.008968', '0.1').high, false)
})
t('missing or odd values never flag', () => {
  assert.equal(X.check('', '1').high, false); assert.equal(X.check(undefined, '1').high, false)
  assert.equal(X.check('abc', '1').high, false); assert.equal(X.check('0', '1').high, false)
})
console.log('fee-check: ' + n + ' passed')
