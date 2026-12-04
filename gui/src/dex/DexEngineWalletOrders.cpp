// Copyright (c) 2026, The Monzero Project
// Distributed under the BSD 3-Clause license.
//
// DexEngine: trading straight from the user's own ETH, BNB and SOL wallets (the Monzero Wallet app).
// An order of an XMZ or XMR pair is not placed at once: the app is asked for the chosen wallet's
// key for that order, the user confirms the order in the app with the PIN or password, and only
// then is the offer posted or taken, with the key attached to that order's folder (see
// DexWalletKeyRing). The key never passes through QML: the bridge hands it over natively.
#include "DexEngine.h"
#include "DexChains.h"
#include "DexWalletService.h"
#include "EvmMarketJob.h"
#include "EvmTradeJob.h"
#include <QFile>
#include <QTimer>
#include <sodium.h>

qint64 DexEngine::DexChains_helperChain(qint64 chainId) {return DexChains::helperChain(chainId);}

QString DexEngine::walletNetworkOf(qint64 chainId) {
    if (!DexChains::known(chainId) && !DexChains::known(DexChains::helperChain(chainId))) return {};
    if (DexChains::solana(chainId)) return QStringLiteral("SOL");
    const qint64 chain=DexChains::helperChain(chainId);
    if (chain==56 || chain==97 || DexChains::usdtBsc(chainId)) return QStringLiteral("BNB");
    return QStringLiteral("ETH");
}

void DexEngine::setTradeFromWallets(bool on) {
    if (m_tradeFromWallets==on) return;
    m_tradeFromWallets=on;
    if (!on) {
        // Orders not yet confirmed are dropped; running trades keep their wallets' keys
        m_walletOrder.keys.wipe();m_walletOrder=WalletOrder{};
    }
    emit walletOrderChanged();
}

void DexEngine::setTradeWallet(const QString &network,const QString &name,const QString &address) {
    if (network!="ETH" && network!="BNB" && network!="SOL") return;
    const QVariantMap now{{"name",name.left(100)},{"address",address.trimmed()}};
    if (name.isEmpty()) {if (!m_tradeWallets.contains(network)) return;m_tradeWallets.remove(network);}
    else if (m_tradeWallets.value(network).toMap()==now) return;
    else m_tradeWallets.insert(network,now);
    emit walletOrderChanged();
}

void DexEngine::clearWalletOrder() {
    // An order still waiting for the user stays (its answer must not be lost)
    if (m_walletOrder.active) return;
    if (m_walletOrderView.isEmpty()) return;
    m_walletOrderView.clear();emit walletOrderChanged();
}

void DexEngine::setWalletOrderState(const QString &state,const QString &error) {
    m_walletOrderView={{"state",state},{"text",m_walletOrder.text},{"network",m_walletOrder.network},{"wallet",m_walletOrder.wallet}};
    if (!error.isEmpty()) m_walletOrderView.insert("error",error.left(300));
    emit walletOrderChanged();
}

QString DexEngine::walletOrderText(EvmMarketJob *job,bool weBuy,const QString &wei,const QString &atoms,const QString &tail) const {
    const qint64 chain=qint64(job->config().value("chainId").toDouble());
    const QString coin=job->pairName().section('/',0,0);
    const QString coinLabel=coin=="USDT-BSC" ? tr("USDT on BNB Smart Chain") : coin=="USDT" ? tr("USDT on Solana") : coin;
    const QString privateCoin=job->xmr() ? QStringLiteral("XMR") : QStringLiteral("XMZ");
    const QString coinText=EvmMarketJob::weiToCoin(wei,DexChains::decimals(chain));
    const QString privateText=EvmMarketJob::weiToCoin(atoms,job->privatePlaces());
    QString text=weBuy ? tr("Buy %1 %2 for %3 %4").arg(privateText,privateCoin,coinText,coinLabel)
                       : tr("Sell %1 %2 for %3 %4").arg(privateText,privateCoin,coinText,coinLabel);
    if (!tail.isEmpty()) text+="\n"+tail;
    return text;
}

bool DexEngine::askWalletOrder(const QString &network,const QString &text,std::function<int(DexWalletKeys &)> place) {
    auto refuse=[this](const QString &why){m_marketMessage=why;emit evmMarketChanged();return false;};
    if (m_walletOrder.active) return refuse(tr("An order is already waiting for your confirmation in Monzero Wallet. Answer it there first."));
    const auto w=m_tradeWallets.value(network).toMap();
    const auto name=w.value("name").toString(),address=w.value("address").toString();
    if (name.isEmpty()) {
        const QString coin=network=="SOL" ? tr("a Solana") : network=="BNB" ? tr("a BNB Smart Chain") : tr("an Ethereum");
        return refuse(tr("Create or restore %1 wallet in the Wallets area first, then choose it under \"Trade from\". Trades run straight from that wallet.").arg(coin));
    }
    if (!m_walletKeys.canSeal() || m_evmSwapSeedHex.isEmpty()) return refuse(tr("Your trading keys are not ready yet: open your XMZ wallet in Monzero first."));
    if (!m_askTradeKey || !m_askTradeKey(network,name,text))
        return refuse(tr("Monzero Wallet is not running, or is too old to trade from your wallets. Open the Wallets area to start it, then place the order again."));
    m_walletOrder.keys.wipe();
    m_walletOrder=WalletOrder{};
    m_walletOrder.active=true;m_walletOrder.network=network;m_walletOrder.wallet=name;m_walletOrder.address=address;
    m_walletOrder.text=text;m_walletOrder.place=std::move(place);
    m_marketMessage.clear();emit evmMarketChanged();
    setWalletOrderState(QStringLiteral("asking"));
    return true;
}

void DexEngine::tradeKeyAnswered(const QString &state,const QString &error,const QString &network,const QString &address,QByteArray &keyHex) {
    DexWalletKeys k;k.network=network;k.wallet=m_walletOrder.wallet;k.address=address;k.keyHex=std::move(keyHex);keyHex=QByteArray();
    if (!m_walletOrder.active || network!=m_walletOrder.network) {k.wipe();return;}
    if (state!="granted") {
        k.wipe();
        m_walletOrder.place=nullptr;m_walletOrder.active=false;
        setWalletOrderState(state=="declined" ? QStringLiteral("declined") : QStringLiteral("failed"),
            error.isEmpty() ? tr("The order was not confirmed in Monzero Wallet, so nothing was placed.") : error);
        return;
    }
    // Only the wallet chosen under "Trade from" (its address is what the user sees here)
    const bool same=network=="SOL" ? address==m_walletOrder.address : address.compare(m_walletOrder.address,Qt::CaseInsensitive)==0;
    if (!same || !k.valid()) {
        k.wipe();
        m_walletOrder.place=nullptr;m_walletOrder.active=false;
        setWalletOrderState(QStringLiteral("failed"),tr("Monzero Wallet answered for another wallet than the one chosen under \"Trade from\", so nothing was placed. Choose the wallet again and place the order again."));
        return;
    }
    m_walletOrder.keys=std::move(k);
    setWalletOrderState(QStringLiteral("placing"));
    placeWalletOrder();
}

void DexEngine::placeWalletOrder() {
    if (!m_walletOrder.active || !m_walletOrder.place) return;
    m_marketMessage.clear();
    const int r=m_walletOrder.place(m_walletOrder.keys);
    // The market is busy with one helper run at a time: try again shortly (up to 90 s)
    if (r<0 && ++m_walletOrder.tries<90) {QTimer::singleShot(1000,this,&DexEngine::placeWalletOrder);return;}
    m_walletOrder.keys.wipe();m_walletOrder.place=nullptr;m_walletOrder.active=false;
    if (r>0) setWalletOrderState(QStringLiteral("placed"));
    else setWalletOrderState(QStringLiteral("failed"),m_marketMessage.isEmpty() ? tr("The order could not be placed now; nothing was locked. Place it again.") : m_marketMessage);
    emit evmMarketChanged();
    refreshWalletHolds();
}

void DexEngine::refreshWalletHolds() {
    // Sealed copies of trades that ran before a restart: known before their markets step them
    const auto root=m_dexWallets ? m_dexWallets->root() : QString();
    if (!m_walletKeysScanned && !root.isEmpty()) {m_walletKeysScanned=true;m_walletKeys.scan(root+"/evm-trades");}
    static const QStringList endedUnlocked{"cancelled","expired","withdrawn","refused","renewed"};
    QStringList holding;
    for (const auto &folder:m_walletKeys.folders()) {
        const bool agreed=QFile::exists(folder+"/journal.json");
        auto *market=evmMarketFor(folder);
        const QString state=market ? market->folderState(folder) : QString();
        // Over: the trade finished (swapped or refunded), or the offer/take ended before anything locked
        if (QFile::exists(folder+"/finished") || (!agreed && endedUnlocked.contains(state))) {m_walletKeys.forget(folder);continue;}
        // A send can only clash with a trade's own transactions once the trade is agreed
        if (agreed) holding.append(folder);
    }
    if (m_holdsSink) m_holdsSink(m_walletKeys.holds(holding));
}
