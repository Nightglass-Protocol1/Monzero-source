// The connectors' version 2 (protocol fee) support: the EVM client against XmzSwapV2, and the
// Solana client's instruction layouts, which must match solana/program-v2 account for account
// (the program's own behaviour is tested in solana/program-tests/tests/fee_v2.rs).
const { expect } = require("chai");
const { ethers } = require("hardhat");
const fs = require("fs");
const path = require("path");
const { Keypair, PublicKey } = require("@solana/web3.js");
const { XmzSwapClient, makeSecret, ZERO } = require("../connectors/XmzSwapClient");
const { SolSwapClient, FEE_BPS_V2 } = require("../connectors/SolSwapClient");

describe("XmzSwapClient version 2", function () {
  it("swaps with the fee kept and withdraws it to the treasury", async function () {
    const [owner, claimer, treasury, anyone] = await ethers.getSigners();
    const swap = await (await ethers.getContractFactory("XmzSwapV2")).deploy(treasury.address, 30, ZERO);
    const addr = await swap.getAddress();
    const ownerClient = new XmzSwapClient(addr, owner, { version: 2 });
    const claimerClient = new XmzSwapClient(addr, claimer, { version: 2 });
    const value = ethers.parseEther("2");
    const fee = await ownerClient.protocolFee(value);
    expect(fee).to.equal(ethers.parseEther("0.006"));

    const c = makeSecret(), r = makeSecret();
    const { swap: s } = await ownerClient.lock({
      claimer: claimer.address, claimCommitment: c.commitment, refundCommitment: r.commitment,
      duration1: 3600, duration2: 3600, asset: ZERO, value, nonce: 1n,
    });
    await ownerClient.confirm(s);
    await claimerClient.claim(s, c.secret);
    expect(await ownerClient.feesOwed()).to.equal(fee);

    const before = await ethers.provider.getBalance(treasury.address);
    await new XmzSwapClient(addr, anyone, { version: 2 }).withdrawFees();
    expect(await ethers.provider.getBalance(treasury.address)).to.equal(before + fee);
  });

  it("reports no protocol fee on version 1 and refuses an unknown version", async function () {
    const v1 = await (await ethers.getContractFactory("XmzSwap")).deploy();
    const [owner] = await ethers.getSigners();
    const addr = await v1.getAddress();
    expect(await new XmzSwapClient(addr, owner).protocolFee(1000000n)).to.equal(0n);
    expect(() => new XmzSwapClient(addr, owner, { version: 3 })).to.throw("version");
  });
});

describe("SolSwapClient version 2", function () {
  const pid = Keypair.generate().publicKey;
  const v1 = new SolSwapClient(pid);
  const v2 = new SolSwapClient(pid, { version: 2 });
  const k = () => Keypair.generate().publicKey;
  const secret = Buffer.alloc(32, 7);
  const [feeVault] = PublicKey.findProgramAddressSync([Buffer.from("fees")], pid);

  it("uses the program's fee: FEE_BPS in program-v2/src/treasury.rs", function () {
    const src = fs.readFileSync(path.join(__dirname, "../solana/program-v2/src/treasury.rs"), "utf8");
    expect(BigInt(/pub const FEE_BPS: u64 = (\d+);/.exec(src)[1])).to.equal(FEE_BPS_V2);
    expect(v2.protocolFee(1000000000n)).to.equal(3000000n);
    expect(v1.protocolFee(1000000000n)).to.equal(0n);
  });

  it("appends the fee vault to every claim, and only on version 2", function () {
    const mint = k();
    const [tokenVault] = v2.tokenFeeVaultPda(mint);
    const cases = [
      ["claim", { claimer: k(), pda: k(), owner: k(), secret }, feeVault],
      ["claimSpl", { claimer: k(), swap: k(), claimerToken: k(), vault: k(), owner: k(), mint, secret }, tokenVault],
      ["claimRelayed", { relayer: k(), swap: k(), claimer: k(), owner: k(), secret, fee: 1n }, feeVault],
      ["claimRelayedSpl", { relayer: k(), swap: k(), claimerToken: k(), relayerToken: k(), vault: k(), owner: k(), mint, secret, fee: 1n }, tokenVault],
    ];
    for (const [name, args, vault] of cases) {
      const a = v1[name](args), b = v2[name](args);
      expect(b.keys.length, name).to.equal(a.keys.length + 1);
      const last = b.keys[b.keys.length - 1];
      expect(last.pubkey.equals(vault), name).to.equal(true);
      expect(last.isWritable && !last.isSigner, name).to.equal(true);
      expect(Buffer.compare(a.data, b.data), name).to.equal(0); // same instruction data
    }
    // refunds never touch a fee vault
    expect(v2.refund({ owner: k(), pda: k(), secret }).keys.length).to.equal(v1.refund({ owner: k(), pda: k(), secret }).keys.length);
  });

  it("builds the fee vault instructions with the program's opcodes, on version 2 only", function () {
    const mint = k(), payer = k(), treasury = k();
    expect(v2.initFeeVault({ payer }).data[0]).to.equal(9);
    expect(v2.initFeeVaultSpl({ payer, mint }).data[0]).to.equal(10);
    const w = v2.withdrawFees({ treasury });
    expect(w.data[0]).to.equal(11);
    expect(w.keys[0].pubkey.equals(feeVault)).to.equal(true);
    expect(v2.withdrawFeesSpl({ mint, treasuryToken: k() }).data[0]).to.equal(12);
    expect(() => v1.initFeeVault({ payer })).to.throw("version 2 only");
  });
});
