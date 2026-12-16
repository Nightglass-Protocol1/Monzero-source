// XmzSwapV2's protocol fee. Everything else in version 2 is covered by XmzSwap.test.js, which
// runs the whole version 1 suite against version 2 with a zero fee.
const { expect } = require("chai");
const { ethers } = require("hardhat");

const D1 = 3 * 3600;
const D2 = 6 * 3600;
const ZERO = ethers.ZeroAddress;
const FEE_BPS = 30n; // 0.3%, the planned mainnet fee
const ONE = ethers.parseEther("1");
const FEE_OF_ONE = (ONE * FEE_BPS) / 10000n; // 0.003

function secret() {
  const w = ethers.Wallet.createRandom();
  return { secret: w.privateKey, commitment: w.address };
}

async function revertsWith(promise, contract, error) {
  try {
    const tx = await promise;
    if (tx?.wait) await tx.wait();
  } catch (e) {
    const data = e.data ?? e.error?.data ?? e.info?.error?.data;
    const parsed = data ? contract.interface.parseError(data) : null;
    expect(parsed?.name ?? e.message, `expected ${error}`).to.equal(error);
    return;
  }
  expect.fail(`expected revert ${error}, but it succeeded`);
}

async function events(tx, contract, name) {
  const receipt = await (await tx).wait();
  return receipt.logs
    .map((l) => { try { return contract.interface.parseLog(l); } catch { return null; } })
    .filter((l) => l?.name === name);
}

describe("XmzSwapV2 protocol fee", function () {
  let Factory, swap, owner, claimer, relayer, stranger, treasury;

  beforeEach(async function () {
    [owner, claimer, relayer, stranger, treasury] = await ethers.getSigners();
    Factory = await ethers.getContractFactory("XmzSwapV2");
    swap = await Factory.deploy(treasury.address, FEE_BPS, ZERO);
  });

  async function create({ asset = ZERO, value = ONE, to = claimer.address, nonce = 1n } = {}) {
    const c = secret();
    const r = secret();
    const tx = await swap.newSwap(to, c.commitment, r.commitment, D1, D2, asset, value, nonce, {
      value: asset === ZERO ? value : 0n,
    });
    const ev = (await events(tx, swap, "New"))[0];
    const s = [owner.address, to, c.commitment, r.commitment, ev.args.timeout1, ev.args.timeout2, asset, value, nonce];
    return { s, id: ev.args.swapId, claimSecret: c.secret, refundSecret: r.secret };
  }

  async function relaySignature(contractAddress, id, fee, relayerAddress) {
    const { chainId } = await ethers.provider.getNetwork();
    const inner = ethers.keccak256(
      ethers.AbiCoder.defaultAbiCoder().encode(
        ["string", "uint256", "address", "bytes32", "uint256", "address"],
        ["XMZ-SWAP-RELAY-V1", chainId, contractAddress, id, fee, relayerAddress],
      ),
    );
    return ethers.Signature.from(await claimer.signMessage(ethers.getBytes(inner)));
  }

  const held = async () => ethers.provider.getBalance(await swap.getAddress());

  describe("deployment", function () {
    it("fixes the treasury and the fee", async function () {
      expect(await swap.TREASURY()).to.equal(treasury.address);
      expect(await swap.FEE_BPS()).to.equal(FEE_BPS);
      expect(await swap.MAX_FEE_BPS()).to.equal(100n);
    });

    it("refuses a zero treasury and a fee above 1%, and accepts exactly 1%", async function () {
      await revertsWith(Factory.deploy(ZERO, FEE_BPS, ZERO), swap, "ZeroAddress");
      await revertsWith(Factory.deploy(treasury.address, 101, ZERO), swap, "FeeAboveCap");
      const max = await Factory.deploy(treasury.address, 100, ZERO);
      expect(await max.protocolFee(ONE)).to.equal(ONE / 100n);
    });

    it("has no function that changes the treasury or the fee", async function () {
      const writes = swap.interface.fragments
        .filter((f) => f.type === "function" && !["view", "pure"].includes(f.stateMutability))
        .map((f) => f.name)
        .sort();
      expect(writes).to.deep.equal(["claim", "claimRelayer", "newSwap", "refund", "setReady", "withdrawFees"]);
    });
  });

  describe("fee amount", function () {
    it("is FEE_BPS of the value, rounded down", async function () {
      expect(await swap.protocolFee(ONE)).to.equal(FEE_OF_ONE);
      expect(await swap.protocolFee(10000n)).to.equal(30n);
      expect(await swap.protocolFee(333n)).to.equal(0n); // 333 * 30 / 10000 = 0.999
      expect(await swap.protocolFee(334n)).to.equal(1n);
    });

    it("charges nothing on a swap too small to round to a fee, and emits no fee event", async function () {
      const { s, claimSecret } = await create({ value: 100n });
      await swap.setReady(s);
      const tx = swap.connect(claimer).claim(s, claimSecret);
      expect(await events(tx, swap, "ProtocolFee")).to.have.length(0);
      expect(await swap.feesOwed(ZERO)).to.equal(0n);
    });
  });

  describe("claims", function () {
    it("pays the claimer the value less the fee and keeps the fee for the treasury", async function () {
      const { s, id, claimSecret } = await create();
      await swap.setReady(s);
      const before = await ethers.provider.getBalance(claimer.address);
      const tx = await swap.connect(claimer).claim(s, claimSecret);
      const receipt = await tx.wait();
      const gas = receipt.gasUsed * receipt.gasPrice;
      expect(await ethers.provider.getBalance(claimer.address)).to.equal(before + ONE - FEE_OF_ONE - gas);
      expect(await swap.feesOwed(ZERO)).to.equal(FEE_OF_ONE);
      expect(await held()).to.equal(FEE_OF_ONE);
      const [fee] = await events(tx, swap, "ProtocolFee");
      expect([...fee.args].map(String)).to.deep.equal([id, ZERO, FEE_OF_ONE].map(String));
      expect(await events(tx, swap, "Claimed")).to.have.length(1);
    });

    it("keeps the fee once from a claimer that re-enters", async function () {
      const attacker = await (await ethers.getContractFactory("ReentrantClaimer")).deploy();
      const { s, claimSecret } = await create({ to: await attacker.getAddress() });
      await swap.setReady(s);
      const call = swap.interface.encodeFunctionData("claim", [s, claimSecret]);
      await attacker.arm(await swap.getAddress(), call);
      await attacker.call(await swap.getAddress(), call);
      expect(await attacker.reentryOk()).to.equal(false);
      expect(await ethers.provider.getBalance(await attacker.getAddress())).to.equal(ONE - FEE_OF_ONE);
      expect(await swap.feesOwed(ZERO)).to.equal(FEE_OF_ONE);
    });
  });

  describe("refunds", function () {
    it("return the whole value, early or after timeout2, with no fee", async function () {
      const a = await create({ nonce: 1n });
      const before = await ethers.provider.getBalance(owner.address);
      const receipt = await (await swap.refund(a.s, a.refundSecret)).wait();
      expect(await ethers.provider.getBalance(owner.address)).to.equal(before + ONE - receipt.gasUsed * receipt.gasPrice);

      const b = await create({ nonce: 2n });
      await swap.setReady(b.s);
      await ethers.provider.send("evm_increaseTime", [D1 + D2]);
      await swap.refund(b.s, b.refundSecret);
      expect(await swap.feesOwed(ZERO)).to.equal(0n);
      expect(await held()).to.equal(0n);
    });
  });

  describe("relayed claims", function () {
    it("pays the claimer the value less the protocol fee and the relayer's fee", async function () {
      const { s, id, claimSecret } = await create();
      await swap.setReady(s);
      const relayFee = ethers.parseEther("0.01");
      const sig = await relaySignature(await swap.getAddress(), id, relayFee, relayer.address);
      const before = await ethers.provider.getBalance(claimer.address);
      await swap.connect(relayer).claimRelayer(s, claimSecret, relayFee, sig.v, sig.r, sig.s);
      expect(await ethers.provider.getBalance(claimer.address)).to.equal(before + ONE - FEE_OF_ONE - relayFee);
      expect(await swap.feesOwed(ZERO)).to.equal(FEE_OF_ONE);
      expect(await held()).to.equal(FEE_OF_ONE);
    });

    it("allows a relay fee of everything after the protocol fee, and refuses one wei more", async function () {
      const { s, id, claimSecret } = await create();
      await swap.setReady(s);
      const tooMuch = ONE - FEE_OF_ONE + 1n;
      const bad = await relaySignature(await swap.getAddress(), id, tooMuch, relayer.address);
      await revertsWith(swap.connect(relayer).claimRelayer(s, claimSecret, tooMuch, bad.v, bad.r, bad.s), swap, "FeeTooHigh");
      const all = ONE - FEE_OF_ONE;
      const ok = await relaySignature(await swap.getAddress(), id, all, relayer.address);
      await swap.connect(relayer).claimRelayer(s, claimSecret, all, ok.v, ok.r, ok.s);
      expect(await swap.feesOwed(ZERO)).to.equal(FEE_OF_ONE);
      expect(await held()).to.equal(FEE_OF_ONE);
    });

    it("refuses a relay signature made for another deployment (version 1)", async function () {
      const v1 = await (await ethers.getContractFactory("XmzSwap")).deploy();
      const { s, id, claimSecret } = await create();
      await swap.setReady(s);
      const sig = await relaySignature(await v1.getAddress(), id, 0n, relayer.address);
      await revertsWith(swap.connect(relayer).claimRelayer(s, claimSecret, 0n, sig.v, sig.r, sig.s), swap, "InvalidRelaySignature");
    });
  });

  describe("tokens", function () {
    async function token(name) {
      const t = await (await ethers.getContractFactory(name)).deploy();
      swap = await Factory.deploy(treasury.address, FEE_BPS, await t.getAddress());
      await t.mint(owner.address, 1000000n);
      await t.approve(await swap.getAddress(), 1000000n);
      return t;
    }

    it("takes only the token it was deployed for", async function () {
      const t = await token("TestToken");
      expect(await swap.TOKEN()).to.equal(await t.getAddress());
      const other = await (await ethers.getContractFactory("TestToken")).deploy();
      await other.mint(owner.address, 1000n);
      await other.approve(await swap.getAddress(), 1000n);
      const c = secret().commitment;
      await revertsWith(swap.newSwap(claimer.address, c, c, D1, D2, await other.getAddress(), 100n, 1n), swap, "UnsupportedAsset");
      const coinOnly = await Factory.deploy(treasury.address, FEE_BPS, ZERO);
      await t.approve(await coinOnly.getAddress(), 1000n);
      await revertsWith(coinOnly.newSwap(claimer.address, c, c, D1, D2, await t.getAddress(), 100n, 1n), coinOnly, "UnsupportedAsset");
      expect(await other.balanceOf(owner.address)).to.equal(1000n);
    });

    for (const name of ["TestToken", "NoReturnToken"]) {
      it(`keeps the fee in the token and withdraws it to the treasury (${name})`, async function () {
        const t = await token(name);
        const asset = await t.getAddress();
        const { s, claimSecret } = await create({ asset, value: 100000n });
        await swap.setReady(s);
        await swap.connect(claimer).claim(s, claimSecret);
        expect(await t.balanceOf(claimer.address)).to.equal(99700n);
        expect(await swap.feesOwed(asset)).to.equal(300n);
        expect(await swap.feesOwed(ZERO)).to.equal(0n);
        await swap.connect(stranger).withdrawFees(asset);
        expect(await t.balanceOf(treasury.address)).to.equal(300n);
        expect(await t.balanceOf(await swap.getAddress())).to.equal(0n);
      });
    }
  });

  describe("withdrawFees", function () {
    it("sends every fee held in an asset to the treasury only, whoever calls it", async function () {
      for (const nonce of [1n, 2n, 3n]) {
        const { s, claimSecret } = await create({ nonce });
        await swap.setReady(s);
        await swap.connect(claimer).claim(s, claimSecret);
      }
      const open = await create({ nonce: 4n }); // still locked: must not be touched
      expect(await swap.feesOwed(ZERO)).to.equal(FEE_OF_ONE * 3n);

      const before = await ethers.provider.getBalance(treasury.address);
      const strangerBefore = await ethers.provider.getBalance(stranger.address);
      const tx = await swap.connect(stranger).withdrawFees(ZERO);
      const receipt = await tx.wait();
      expect(await ethers.provider.getBalance(treasury.address)).to.equal(before + FEE_OF_ONE * 3n);
      expect(await ethers.provider.getBalance(stranger.address)).to.equal(strangerBefore - receipt.gasUsed * receipt.gasPrice);
      const [w] = await events(tx, swap, "FeesWithdrawn");
      expect([...w.args].map(String)).to.deep.equal([ZERO, FEE_OF_ONE * 3n].map(String));
      expect(await swap.feesOwed(ZERO)).to.equal(0n);
      expect(await held()).to.equal(ONE); // the open swap's value, intact

      await revertsWith(swap.withdrawFees(ZERO), swap, "NothingToWithdraw");
      await swap.refund(open.s, open.refundSecret);
      expect(await held()).to.equal(0n);
    });

    it("never blocks a claim when the treasury cannot receive, and keeps the fees owed", async function () {
      const rejecting = await (await ethers.getContractFactory("RejectEther")).deploy();
      swap = await Factory.deploy(await rejecting.getAddress(), FEE_BPS, ZERO);
      const { s, claimSecret } = await create();
      await swap.setReady(s);
      await swap.connect(claimer).claim(s, claimSecret);
      expect(await swap.feesOwed(ZERO)).to.equal(FEE_OF_ONE);
      await revertsWith(swap.withdrawFees(ZERO), swap, "TransferFailed");
      expect(await swap.feesOwed(ZERO)).to.equal(FEE_OF_ONE);
      expect(await held()).to.equal(FEE_OF_ONE);
    });
  });
});
