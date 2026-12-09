const $ = (selector) => document.querySelector(selector);
const view = $('#view');
const content = $('#content');
const number = new Intl.NumberFormat('en-GB');
const atomic = 100_000_000_000;
let chainInfo = null;

const escapeHtml = (value) => String(value ?? '').replace(/[&<>'"]/g, (char) => ({'&':'&amp;','<':'&lt;','>':'&gt;',"'":'&#39;','"':'&quot;'}[char]));
const shortHash = (hash, size = 12) => hash ? `${hash.slice(0, size)}…${hash.slice(-8)}` : '—';
const xmz = (value) => `${(Number(value || 0) / atomic).toLocaleString('en-GB', {maximumFractionDigits: 11})} XMZ`;
const date = (timestamp) => timestamp ? new Date(timestamp * 1000).toLocaleString() : '—';
const age = (timestamp) => {
  const seconds = Math.max(0, Math.floor(Date.now() / 1000 - timestamp));
  if (seconds < 60) return `${seconds}s ago`;
  if (seconds < 3600) return `${Math.floor(seconds / 60)}m ago`;
  if (seconds < 86400) return `${Math.floor(seconds / 3600)}h ago`;
  return `${Math.floor(seconds / 86400)}d ago`;
};

async function api(action, data = {}) {
  const response = await fetch('api.php', {method:'POST', headers:{'Content-Type':'application/json'}, body:JSON.stringify({action, ...data})});
  const result = await response.json().catch(() => ({}));
  if (!response.ok || result.error) throw new Error(result.error || `HTTP ${response.status}`);
  return result;
}

function loading(label = 'Loading chain data…') { view.innerHTML = `<div class="loading"><span></span>${escapeHtml(label)}</div>`; }
function showError(message = '', title = 'Nothing found') {
  const fragment = $('#error-template').content.cloneNode(true);
  fragment.querySelector('strong').textContent = title;
  if (message) fragment.querySelector('p').textContent = message;
  view.replaceChildren(fragment);
}

function updateStats(info, latestHeader = null) {
  chainInfo = info;
  $('#stat-height').textContent = number.format(info.height || 0);
  $('#stat-difficulty').textContent = number.format(info.difficulty || 0);
  $('#stat-hashrate').textContent = `${number.format(Math.round((info.difficulty || 0) / (info.target || 120)))} H/s estimated`;
  // Difficulty / 120 lags when miners join or leave; prefer the rate measured over the newest blocks
  fetch('/api/v1/network/hashrate/', { cache: 'no-store', credentials: 'omit' })
    .then((r) => (r.ok ? r.json() : null))
    .then((j) => {
      const rate = Number(j && j.data && j.data.hashrate_estimate);
      if (Number.isFinite(rate) && rate > 0) $('#stat-hashrate').textContent = `${number.format(Math.round(rate))} H/s estimated`;
    })
    .catch(() => {});
  $('#stat-transactions').textContent = number.format(info.tx_count || 0);
  $('#stat-connections').textContent = info.restricted
    ? 'HIDDEN'
    : number.format((info.incoming_connections_count || 0) + (info.outgoing_connections_count || 0));
  $('#stat-connections').title = info.restricted
    ? 'Connection counts are intentionally hidden by the public restricted RPC.'
    : 'Current incoming and outgoing P2P connections.';
  const tipAgeSeconds = latestHeader?.timestamp
    ? Math.floor(Date.now() / 1000 - latestHeader.timestamp)
    : null;
  const tipFresh = tipAgeSeconds !== null && tipAgeSeconds <= 1800 && tipAgeSeconds >= -300;
  const peerCount = (info.incoming_connections_count || 0) + (info.outgoing_connections_count || 0);
  if (info.status !== 'OK') {
    $('#node-label').textContent = info.status || 'Node unavailable';
    $('#node-dot').className = 'offline';
  } else if (info.synchronized !== true) {
    $('#node-label').textContent = 'Node unsynchronized';
    $('#node-dot').className = 'offline';
  } else if (!tipFresh) {
    $('#node-label').textContent = 'Network tip stale';
    $('#node-dot').className = 'offline';
  } else if (peerCount < 2) {
    $('#node-label').textContent = 'Network under-peered';
    $('#node-dot').className = 'offline';
  } else {
    $('#node-label').textContent = 'Node synchronized';
    $('#node-dot').className = 'online';
  }
}

function headerTitle(kicker, title) {
  $('.section-title').innerHTML = `<div><p class="eyebrow">${escapeHtml(kicker)}</p><h2>${title}</h2></div><a class="back" href="#/">← Recent blocks</a>`;
}

async function showBlocks() {
  loading();
  $('.section-title').innerHTML = `<div><p class="eyebrow">Live ledger</p><h2>Recent blocks</h2></div><button id="refresh" class="ghost" type="button">Refresh</button>`;
  try {
    const result = await api('blocks', {limit: 15});
    updateStats(result.info, result.headers[0] || null);
    view.innerHTML = `<div class="table-wrap"><table><thead><tr><th>Height</th><th>Age</th><th>Block hash</th><th>Transactions</th><th>Difficulty</th><th>Reward</th><th>Size</th></tr></thead><tbody>${result.headers.map((block) => `
      <tr><td><a class="link" href="#/block/${escapeHtml(block.height)}">${number.format(block.height)}</a></td><td class="muted">${age(block.timestamp)}</td><td><a class="link hash truncate" title="${escapeHtml(block.hash)}" href="#/block/${escapeHtml(block.hash)}">${escapeHtml(shortHash(block.hash))}</a></td><td>${number.format(block.num_txes || 0)}</td><td class="muted">${number.format(block.difficulty || 0)}</td><td class="reward">${xmz(block.reward)}</td><td class="muted">${number.format(block.block_size || block.block_weight || 0)} B</td></tr>`).join('')}</tbody></table></div>`;
    $('#refresh').addEventListener('click', showBlocks);
  } catch (error) { showError(error.message); setOffline(); }
}

async function showBlock(value) {
  loading('Loading block…');
  try {
    const input = /^\d+$/.test(value) ? {height:Number(value)} : {hash:value};
    const block = await api('block', input);
    const h = block.block_header || {};
    headerTitle('Block', `#${number.format(h.height ?? input.height)}`);
    const txs = block.tx_hashes || [];
    view.innerHTML = `<div class="detail-grid">
      ${datum('Block hash', `<code>${escapeHtml(h.hash)}</code>`)}
      ${datum('Timestamp', `<strong>${escapeHtml(date(h.timestamp))}</strong>`)}
      ${datum('Age', `<strong>${escapeHtml(age(h.timestamp))}</strong>`)}
      ${datum('Reward', `<strong class="big">${xmz(h.reward)}</strong>`)}
      ${datum('Difficulty', `<strong>${number.format(h.difficulty || 0)}</strong>`)}
      ${datum('Transactions', `<strong>${number.format(h.num_txes || txs.length)}</strong>`)}
      ${datum('Block size', `<strong>${number.format(h.block_size || h.block_weight || 0)} bytes</strong>`)}
      ${datum('Nonce', `<strong>${number.format(h.nonce || 0)}</strong>`)}
      ${datum('Version', `<strong>v${h.major_version ?? '—'}.${h.minor_version ?? '—'}</strong>`)}
      ${datum('Previous block', h.prev_hash ? `<a class="link hash truncate" href="#/block/${escapeHtml(h.prev_hash)}">${escapeHtml(shortHash(h.prev_hash))}</a>` : '<strong>Genesis</strong>')}
      ${datum('Proof-of-work hash', `<code>${escapeHtml(h.pow_hash || 'Not requested')}</code>`)}
      ${datum('Confirmations', `<strong>${chainInfo ? number.format(Math.max(0, chainInfo.height - h.height)) : '—'}</strong>`)}
    </div>
    <h3 class="subheading">Transactions in this block</h3>
    ${txs.length ? `<div class="table-wrap"><table><thead><tr><th>#</th><th>Transaction hash</th></tr></thead><tbody>${txs.map((hash, i) => `<tr><td class="muted">${i + 1}</td><td><a class="link hash" href="#/tx/${escapeHtml(hash)}">${escapeHtml(hash)}</a></td></tr>`).join('')}</tbody></table></div>` : '<div class="empty"><strong>Coinbase only</strong><p>This block contains no regular transactions.</p></div>'}
    <details class="raw"><summary>Raw block JSON</summary><pre>${escapeHtml(JSON.stringify(block, null, 2))}</pre></details>`;
  } catch (error) { await tryTransaction(value, error); }
}

async function tryTransaction(value, originalError) {
  if (!/^[0-9a-f]{64}$/i.test(value)) return showError(originalError.message);
  try { await showTransaction(value); }
  catch {
    try { await showAsset(value); }
    catch { showError('No block, transaction, or asset matched this hash.'); }
  }
}

async function showTransaction(hash) {
  loading('Loading transaction…');
  const result = await api('transaction', {hash});
  const tx = result.txs?.[0] || {};
  let decoded = {};
  try { decoded = JSON.parse(tx.as_json || result.txs_as_json?.[0] || '{}'); } catch {}
  headerTitle('Transaction', `<span class="truncate" title="${escapeHtml(hash)}">${escapeHtml(shortHash(hash, 16))}</span>`);
  const vin = decoded.vin || [];
  const vout = decoded.vout || [];
  view.innerHTML = `<div class="detail-grid">
    ${datum('Transaction hash', `<code>${escapeHtml(hash)}</code>`)}
    ${datum('Block height', tx.block_height != null ? `<a class="link" href="#/block/${escapeHtml(tx.block_height)}">${number.format(tx.block_height)}</a>` : '<strong>Unconfirmed</strong>')}
    ${datum('Confirmations', `<strong>${number.format(tx.confirmations || 0)}</strong>`)}
    ${datum('Fee', `<strong class="orange">${xmz(tx.fee || decoded.rct_signatures?.txnFee || 0)}</strong>`)}
    ${datum('Size', `<strong>${number.format(tx.size || tx.weight || 0)} bytes</strong>`)}
    ${datum('Version', `<strong>${decoded.version ?? '—'}</strong>`)}
    ${datum('Inputs', `<strong>${number.format(vin.length)}</strong>`)}
    ${datum('Outputs', `<strong>${number.format(vout.length)}</strong>`)}
    ${datum('In pool', `<strong>${tx.in_pool ? 'Yes' : 'No'}</strong>`)}
  </div><details class="raw" open><summary>Decoded transaction JSON</summary><pre>${escapeHtml(JSON.stringify(decoded, null, 2))}</pre></details>`;
}

const assetClasses = {1:'Fungible token', 2:'NFT', 3:'Collection', 4:'Edition'};
const zeroHash = /^0{64}$/;
function assetAmount(value, decimals = 0) {
  try {
    const places = Math.max(0, Math.min(255, Number(decimals) || 0));
    const raw = BigInt(value || 0);
    if (!places) return raw.toString();
    const scale = 10n ** BigInt(places);
    const fraction = (raw % scale).toString().padStart(places, '0').replace(/0+$/, '');
    return `${raw / scale}${fraction ? `.${fraction}` : ''}`;
  } catch { return String(value ?? '—'); }
}

async function showAssets() {
  headerTitle('Node-reported registry', 'Assets & NFTs');
  loading('Loading asset registry…');
  try {
    const result = await api('assets', {offset:0, count:100});
    headerTitle('Node-reported registry', 'Assets & NFTs');
    if (result.supported !== true || typeof result.active !== 'boolean' || !Array.isArray(result.assets) || !Number.isSafeInteger(result.total) || result.total < result.assets.length) throw new Error('Asset registry is unavailable. No asset count or activation state has been established.');
    const assets = result.assets;
    view.innerHTML = `${result.active ? '' : '<div class="notice"><strong>Assets are inactive</strong><p>This node reports that the asset hard fork is not active. Entries shown here are authenticated development-state records, not transferable production assets.</p></div>'}
      ${assets.length ? `<div class="table-wrap"><table><thead><tr><th>Asset</th><th>Class</th><th>Supply</th><th>Issued at</th><th>Metadata trust</th></tr></thead><tbody>${assets.map((asset) => `
        <tr><td><a class="link hash" href="#/asset/${escapeHtml(asset.asset_id)}">${escapeHtml(shortHash(asset.asset_id, 16))}</a></td><td>${escapeHtml(assetClasses[asset.asset_class] || `Unknown (${asset.asset_class})`)}</td><td>${escapeHtml(assetAmount(asset.atomic_supply, asset.display_decimals))}</td><td><a class="link" href="#/block/${escapeHtml(asset.height)}">#${number.format(asset.height || 0)}</a></td><td>${asset.collection_id ? '<span class="trust verified">Controller-authorized member</span>' : '<span class="trust">Issuer-signed descriptor</span>'}</td></tr>`).join('')}</tbody></table></div>` : '<div class="empty"><strong>No registered assets</strong><p>This node reports no registered assets in this response. This is not independent verification of the network state.</p></div>'}
      <p class="registry-note">Showing ${number.format(assets.length)} of ${number.format(result.total || 0)} records. External metadata is never trusted solely because its reference appears on-chain.</p>`;
  } catch (error) { showError('The asset registry could not be read. Asset count and activation state are unknown.', 'Asset registry unavailable'); }
}

async function showAsset(assetId) {
  loading('Loading asset…');
  const result = await api('asset', {asset_id:assetId});
  const asset = result.asset || {};
  const collectionAuthorized = Boolean(asset.collection_id);
  const hasMetadataHash = asset.metadata_content_hash && !zeroHash.test(asset.metadata_content_hash);
  headerTitle(assetClasses[asset.asset_class] || 'Asset', `<span class="truncate" title="${escapeHtml(asset.asset_id)}">${escapeHtml(shortHash(asset.asset_id, 16))}</span>`);
  view.innerHTML = `${result.active ? '' : '<div class="notice"><strong>Inactive network feature</strong><p>This record is displayed for verification and development. The connected network does not currently permit active asset transactions.</p></div>'}
    <div class="detail-grid">
      ${datum('Asset ID', `<code>${escapeHtml(asset.asset_id)}</code>`)}
      ${datum('Class', `<strong>${escapeHtml(assetClasses[asset.asset_class] || `Unknown (${asset.asset_class})`)}</strong>`)}
      ${datum('Fixed supply', `<strong class="big">${escapeHtml(assetAmount(asset.atomic_supply, asset.display_decimals))}</strong>`)}
      ${datum('Display decimals', `<strong>${number.format(asset.display_decimals || 0)}</strong>`)}
      ${datum('Issuance height', `<a class="link" href="#/block/${escapeHtml(asset.height)}">#${number.format(asset.height || 0)}</a>`)}
      ${datum('Issuer key', `<code>${escapeHtml(asset.issuer_key)}</code>`)}
      ${datum('Collection authority', collectionAuthorized ? `<span class="trust verified">Controller-authorized</span><a class="link hash" href="#/asset/${escapeHtml(asset.collection_id)}">${escapeHtml(shortHash(asset.collection_id, 16))}</a>` : '<span class="trust">Standalone issuance</span>')}
      ${datum('Metadata content hash', hasMetadataHash ? `<code>${escapeHtml(asset.metadata_content_hash)}</code>` : '<strong>Not committed</strong>')}
      ${datum('External metadata reference', asset.metadata_reference ? `<code>${escapeHtml(asset.metadata_reference)}</code><small class="warning">Untrusted until downloaded content matches the signed hash.</small>` : '<strong>None</strong>')}
      ${datum('Known outputs', `<strong>${number.format(result.output_total || 0)}</strong>`)}
    </div>
    <h3 class="subheading">Confidential outputs</h3>
    ${(result.outputs || []).length ? `<div class="table-wrap"><table><thead><tr><th>Output ID</th><th>Height</th><th>Index</th><th>Commitment</th></tr></thead><tbody>${result.outputs.map((output) => `<tr><td><code>${escapeHtml(shortHash(output.output_id, 14))}</code></td><td><a class="link" href="#/block/${escapeHtml(output.height)}">#${number.format(output.height || 0)}</a></td><td>${number.format(output.output_index || 0)}</td><td><code>${escapeHtml(shortHash(output.commitment, 14))}</code></td></tr>`).join('')}</tbody></table></div>` : '<div class="empty"><strong>No live outputs</strong><p>No unspent confidential outputs are recorded for this asset.</p></div>'}`;
}

// Monzero (CryptoNote) base58: 8-byte blocks encoded as 11 characters.
const base58Alphabet = '123456789ABCDEFGHJKLMNPQRSTUVWXYZabcdefghijkmnopqrstuvwxyz';
const base58BlockSizes = [0, 2, 3, 5, 6, 7, 9, 10, 11];
function base58Decode(text) {
  const bytes = [];
  for (let start = 0; start < text.length; start += 11) {
    const chunk = text.slice(start, start + 11);
    const size = base58BlockSizes.indexOf(chunk.length);
    if (size < 1) return null;
    let value = 0n;
    for (const char of chunk) {
      const digit = base58Alphabet.indexOf(char);
      if (digit < 0) return null;
      value = value * 58n + BigInt(digit);
    }
    if (value >= 1n << BigInt(size * 8)) return null;
    for (let i = size - 1; i >= 0; i--) bytes.push(Number((value >> BigInt(i * 8)) & 0xffn));
  }
  return bytes;
}
// Keccak-256 (original padding, as CryptoNote uses) for the 4-byte address checksum.
const keccakRc = [0x1n, 0x8082n, 0x800000000000808an, 0x8000000080008000n, 0x808bn, 0x80000001n, 0x8000000080008081n, 0x8000000000008009n, 0x8an, 0x88n, 0x80008009n, 0x8000000an, 0x8000808bn, 0x800000000000008bn, 0x8000000000008089n, 0x8000000000008003n, 0x8000000000008002n, 0x8000000000000080n, 0x800an, 0x800000008000000an, 0x8000000080008081n, 0x8000000000008080n, 0x80000001n, 0x8000000080008008n];
const keccakRot = [0, 1, 62, 28, 27, 36, 44, 6, 55, 20, 3, 10, 43, 25, 39, 41, 45, 15, 21, 8, 18, 2, 61, 56, 14];
const mask64 = (1n << 64n) - 1n;
const rotl = (x, n) => n ? ((x << BigInt(n)) | (x >> BigInt(64 - n))) & mask64 : x;
function keccak256(input) {
  const rate = 136;
  const data = [...input, 0x01];
  while (data.length % rate) data.push(0);
  data[data.length - 1] |= 0x80;
  const s = new Array(25).fill(0n);
  for (let off = 0; off < data.length; off += rate) {
    for (let i = 0; i < rate / 8; i++) {
      let lane = 0n;
      for (let b = 7; b >= 0; b--) lane = (lane << 8n) | BigInt(data[off + i * 8 + b]);
      s[i] ^= lane;
    }
    for (let round = 0; round < 24; round++) {
      const c = [0, 1, 2, 3, 4].map((x) => s[x] ^ s[x + 5] ^ s[x + 10] ^ s[x + 15] ^ s[x + 20]);
      for (let x = 0; x < 5; x++) { const d = c[(x + 4) % 5] ^ rotl(c[(x + 1) % 5], 1); for (let y = 0; y < 25; y += 5) s[y + x] ^= d; }
      const b = new Array(25);
      for (let x = 0; x < 5; x++) for (let y = 0; y < 5; y++) b[y + 5 * ((2 * x + 3 * y) % 5)] = rotl(s[x + 5 * y], keccakRot[x + 5 * y]);
      for (let x = 0; x < 5; x++) for (let y = 0; y < 25; y += 5) s[y + x] = b[y + x] ^ (~b[y + (x + 1) % 5] & mask64 & b[y + (x + 2) % 5]);
      s[0] ^= keccakRc[round];
    }
  }
  const out = [];
  for (let i = 0; i < 4; i++) for (let b = 0; b < 8; b++) out.push(Number((s[i] >> BigInt(8 * b)) & 0xffn));
  return out;
}
const addressKinds = {86: ['Standard address', 69], 87: ['Integrated address', 77], 88: ['Subaddress', 69]};
function addressKind(address) {
  if (!/^[1-9A-HJ-NP-Za-km-z]{95}$|^[1-9A-HJ-NP-Za-km-z]{106}$/.test(address)) return null;
  const bytes = base58Decode(address);
  if (!bytes) return null;
  const kind = addressKinds[bytes[0]];
  if (!kind || kind[1] !== bytes.length) return null;
  const checksum = keccak256(bytes.slice(0, -4)).slice(0, 4);
  return checksum.every((byte, i) => byte === bytes[bytes.length - 4 + i]) ? kind[0] : null;
}

function showAddress(address) {
  const kind = addressKind(address);
  if (!kind) return showError('This is not a valid Monzero mainnet address.', 'Invalid address');
  headerTitle('Address', `<span class="truncate" title="${escapeHtml(address)}">${escapeHtml(shortHash(address, 16))}</span>`);
  view.innerHTML = `<div class="notice"><strong>Balances and history are private</strong><p>Monzero is a privacy coin. Stealth addresses mean no payment on the blockchain names this address, so no explorer can list its balance or transactions. Only the holder's wallet (or someone given its view key) can see them. To prove a payment, the sender can share the transaction hash and its transaction key.</p></div>
    <div class="detail-grid">
      ${datum('Address', `<code>${escapeHtml(address)}</code>`)}
      ${datum('Type', `<strong>${escapeHtml(kind)}</strong>`)}
      ${datum('Network', '<strong>Monzero mainnet</strong>')}
      ${datum('Balance', '<strong>Private</strong>')}
      ${datum('Transactions', '<strong>Private</strong>')}
    </div>`;
}

function datum(label, value) { return `<div class="datum"><span>${escapeHtml(label)}</span>${value}</div>`; }
function setOffline() { $('#node-dot').className = 'offline'; $('#node-label').textContent = 'Node unavailable'; }

async function route() {
  const route = location.hash.replace(/^#\/?/, '').split('/').filter(Boolean);
  if (location.hash) content.scrollIntoView({behavior:'smooth', block:'start'});
  if (!route.length) return showBlocks();
  if (route[0] === 'assets') return showAssets();
  if (route[0] === 'asset' && route[1]) {
    try { return await showAsset(route[1]); } catch (error) { return showError(error.message); }
  }
  if (route[0] === 'block' && route[1]) return showBlock(route[1]);
  if (route[0] === 'address' && route[1]) return showAddress(decodeURIComponent(route[1]));
  if (route[0] === 'tx' && route[1]) {
    try { return await showTransaction(route[1]); } catch (error) { return showError(error.message); }
  }
  showError();
}

$('#search-form').addEventListener('submit', (event) => {
  event.preventDefault();
  const value = $('#search-input').value.trim();
  if (/^\d+$/.test(value) || /^[0-9a-f]{64}$/i.test(value)) location.hash = `#/block/${value}`;
  else if (/^[1-9A-HJ-NP-Za-km-z]{95,106}$/.test(value)) location.hash = `#/address/${value}`;
  else showError('Enter a numeric block height, a 64-character hexadecimal hash, or a Monzero address.');
});
$('#latest-search').addEventListener('click', () => { if (chainInfo?.height) location.hash = `#/block/${chainInfo.height - 1}`; });
window.addEventListener('hashchange', route);
api('info').then(updateStats).catch(setOffline);
route();
setInterval(() => api('info').then(updateStats).catch(setOffline), 30000);
