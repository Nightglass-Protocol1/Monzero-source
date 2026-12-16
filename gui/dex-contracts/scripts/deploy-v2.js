// Deploys XmzSwapV2 (the swap contract with the protocol fee) on any configured EVM chain.
//   MONZERO_TREASURY=0x... MONZERO_TOKEN=0x... npx hardhat run --network <name> scripts/deploy-v2.js
//
//   MONZERO_TREASURY  the address that receives the fees (the operator's Ledger address);
//                     required, EIP-55 checksummed, never the deployer.
//   MONZERO_TOKEN     the one token the contract takes besides the chain's coin (USDT on this
//                     chain), EIP-55 checksummed, or "none" for the coin only; required.
//   MONZERO_FEE_BPS   the fee in basis points, default 30 (0.3%); the contract caps it at 100.
//
// Mainnet chains also need MONZERO_DEX_EVM_MAINNET=I_ACCEPT_REAL_FUNDS_RISK (as deploy.js).
// Records deployments/<network>-v2.json, refuses to overwrite one, and checks the code on chain
// is the compiled code (with the treasury and fee filled in) and reads both back.
const { ethers, artifacts, network } = require("hardhat");
const fs = require("fs");
const path = require("path");

const MAINNET = { 1: "ethereum", 56: "bsc", 8453: "base", 42161: "arbitrum", 137: "polygon" };
const NAME = "XmzSwapV2";

function settings(deployer) {
  const treasury = process.env.MONZERO_TREASURY || "";
  if (!ethers.isAddress(treasury) || ethers.getAddress(treasury) !== treasury) {
    throw new Error("set MONZERO_TREASURY to the fee address, EIP-55 checksummed (copy it from Ledger Live)");
  }
  if (treasury === ethers.ZeroAddress) throw new Error("MONZERO_TREASURY is the zero address");
  if (treasury === deployer) throw new Error("MONZERO_TREASURY is the deployer's hot key: use the Ledger address");
  const feeBps = Number(process.env.MONZERO_FEE_BPS ?? 30);
  if (!Number.isInteger(feeBps) || feeBps < 0 || feeBps > 100) throw new Error("MONZERO_FEE_BPS must be 0..100");
  const asked = process.env.MONZERO_TOKEN || "";
  const token = asked === "none" ? ethers.ZeroAddress : asked;
  if (asked !== "none" && (!ethers.isAddress(asked) || ethers.getAddress(asked) !== asked || asked === ethers.ZeroAddress)) {
    throw new Error('set MONZERO_TOKEN to the token address, EIP-55 checksummed, or "none"');
  }
  return { treasury, feeBps, token };
}

// The runtime code with every immutable (TREASURY, FEE_BPS, TOKEN) zeroed, so the code on chain can
// be compared with the compiled artifact
async function masked(code) {
  const info = await artifacts.getBuildInfo(`contracts/${NAME}.sol:${NAME}`);
  const refs = info.output.contracts[`contracts/${NAME}.sol`][NAME].evm.deployedBytecode.immutableReferences || {};
  const bytes = ethers.getBytes(code);
  for (const list of Object.values(refs)) for (const { start, length } of list) bytes.fill(0, start, start + length);
  return ethers.hexlify(bytes);
}

async function main() {
  const id = Number((await ethers.provider.getNetwork()).chainId);
  const isMainnet = id in MAINNET;
  if (isMainnet && process.env.MONZERO_DEX_EVM_MAINNET !== "I_ACCEPT_REAL_FUNDS_RISK") {
    throw new Error(`chain ${id} (${MAINNET[id]}) is mainnet with real funds; set MONZERO_DEX_EVM_MAINNET=I_ACCEPT_REAL_FUNDS_RISK to opt in`);
  }
  const out = path.join(__dirname, "..", "deployments", `${network.name}-v2.json`);
  if (fs.existsSync(out)) throw new Error(`${out} exists: already deployed (delete it to deploy a new contract)`);

  const [deployer] = await ethers.getSigners();
  const { treasury, feeBps, token } = settings(deployer.address);
  if (token !== ethers.ZeroAddress && (await ethers.provider.getCode(token)) === "0x") throw new Error("MONZERO_TOKEN is not a contract on this chain");
  const balance = await ethers.provider.getBalance(deployer);
  console.log(`network ${network.name} (chain ${id}) deployer ${deployer.address} balance ${ethers.formatEther(balance)}`);
  console.log(`treasury ${treasury}  fee ${feeBps} bps (${feeBps / 100}%)  token ${token}`);

  const swap = await (await ethers.getContractFactory(NAME, deployer)).deploy(treasury, feeBps, token);
  const tx = swap.deploymentTransaction();
  console.log("deploy tx", tx.hash);
  const local = id === 31337; // Hardhat's in-process chain mines only on demand
  const receipt = await tx.wait(isMainnet ? 5 : local ? 1 : 3);
  const address = await swap.getAddress();

  const onChain = await ethers.provider.getCode(address);
  const artifact = await artifacts.readArtifact(NAME);
  if ((await masked(onChain)) !== (await masked(artifact.deployedBytecode))) {
    throw new Error("runtime code on chain differs from the compiled artifact");
  }
  if ((await swap.TREASURY()) !== treasury) throw new Error("TREASURY on chain differs");
  if (Number(await swap.FEE_BPS()) !== feeBps) throw new Error("FEE_BPS on chain differs");
  if ((await swap.TOKEN()) !== token) throw new Error("TOKEN on chain differs");

  const record = {
    network: network.name,
    chainId: id,
    contract: address,
    version: 2,
    treasury,
    feeBps,
    token,
    deployer: deployer.address,
    deployTx: tx.hash,
    block: receipt.blockNumber,
    gasUsed: receipt.gasUsed.toString(),
    runtimeCodeKeccak: ethers.keccak256(onChain),
    compiler: "solc 0.8.28, optimizer 200 runs, evm cancun",
    deployedAt: new Date().toISOString(),
  };
  fs.mkdirSync(path.dirname(out), { recursive: true });
  fs.writeFileSync(out, JSON.stringify(record, null, 2) + "\n");
  console.log("deployed + verified:\n" + JSON.stringify(record, null, 2));
}

main().catch((e) => { console.error(e); process.exit(1); });
