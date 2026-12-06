// Sends the protocol fees an XmzSwapV2 deployment holds to its treasury (the Ledger address
// fixed at deployment). Any funded account may send this: the contract pays the treasury only,
// so the Ledger itself never has to sign or hold gas money.
//   npx hardhat run --network <name> scripts/withdraw-fees.js
// Reads the contract from deployments/<network>-v2.json; MONZERO_FEE_ASSETS (comma-separated
// token addresses) adds tokens to the native coin, e.g. the chain's USDT.
const { ethers, network } = require("hardhat");
const fs = require("fs");
const path = require("path");

async function main() {
  const file = path.join(__dirname, "..", "deployments", `${network.name}-v2.json`);
  if (!fs.existsSync(file)) throw new Error(`${file} not found: no version 2 deployment on ${network.name}`);
  const { contract, treasury } = JSON.parse(fs.readFileSync(file, "utf8"));
  const swap = await ethers.getContractAt("XmzSwapV2", contract);
  if ((await swap.TREASURY()) !== treasury) throw new Error("treasury on chain differs from the deployment record");

  const assets = [ethers.ZeroAddress, ...(process.env.MONZERO_FEE_ASSETS || "").split(",").filter(Boolean).map((a) => ethers.getAddress(a.trim()))];
  for (const asset of assets) {
    const owed = await swap.feesOwed(asset);
    const label = asset === ethers.ZeroAddress ? "native coin" : asset;
    if (owed === 0n) { console.log(`${label}: nothing owed`); continue; }
    const tx = await swap.withdrawFees(asset);
    await tx.wait();
    console.log(`${label}: ${owed} base units to ${treasury} (tx ${tx.hash})`);
  }
}

main().catch((e) => { console.error(e); process.exit(1); });
