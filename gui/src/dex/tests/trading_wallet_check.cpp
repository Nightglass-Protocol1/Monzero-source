// Copyright (c) 2026, The Monzero Project
// Distributed under the BSD 3-Clause license.
// Testnet check of the real trading-wallet path (not part of the app): derive the trading keys from
// a home wallet's spend key exactly as the app does (DexWalletDerivedKeys), write the XMZ trading
// wallet with the app's own maker (DexTradingWalletMaker, the wallet library), open it again with
// the wallet library and print what the shell check compares with the wallet RPC and the CLI.
//   trading_wallet_check SPEND_KEY_HEX WALLET_PATH PASSWORD RESTORE_HEIGHT [--testnet|--stagenet|""]
#include "../DexWalletDerivedKeys.h"
#include "../DexTradingWalletMaker.h"
#include "wallet/api/wallet2_api.h"
#include <QJsonDocument>
#include <QJsonObject>
#include <cstdio>

int main(int argc,char **argv) {
    if (argc<5) {std::fprintf(stderr,"usage: %s SPEND_KEY_HEX WALLET_PATH PASSWORD RESTORE_HEIGHT [NETWORK_FLAG]\n",argv[0]);return 2;}
    const QString flag=argc>5 ? QString::fromLatin1(argv[5]) : QString();
    auto keys=DexWalletDerivedKeys::derive(QString::fromLatin1(argv[1]));
    if (!keys.ok) {std::fprintf(stderr,"derive failed\n");return 1;}
    const QString path=QString::fromLocal8Bit(argv[2]);
    const QByteArray password(argv[3]);
    const quint64 height=QByteArray(argv[4]).toULongLong();
    if (!makeDexTradingWallet(path,password,keys.xmzTradingSpendKeyHex,height,flag)) {std::fprintf(stderr,"make failed\n");return 1;}
    // Open it again as any wallet: its address, keys and restore height
    auto *manager=Monero::WalletManagerFactory::getWalletManager();
    const auto net=flag=="--testnet" ? Monero::TESTNET : flag=="--stagenet" ? Monero::STAGENET : Monero::MAINNET;
    Monero::Wallet *w=manager->openWallet(path.toStdString(),password.toStdString(),net);
    if (!w || w->status()!=Monero::Wallet::Status_Ok) {std::fprintf(stderr,"reopen failed\n");return 1;}
    const QJsonObject out{{"tradingSpendKey",QString::fromLatin1(keys.xmzTradingSpendKeyHex)},
        {"walletSpendKey",QString::fromStdString(w->secretSpendKey())},{"address",QString::fromStdString(w->address(0,0))},
        {"restoreHeight",QString::number(w->getRefreshFromBlockHeight())},{"swapSeed",QString::fromLatin1(keys.swapSeedHex)},
        {"evmKey",QString::fromLatin1(keys.evmKeyHex)}};
    manager->closeWallet(w,false);
    DexWalletDerivedKeys::wipe(keys);
    std::printf("%s\n",QJsonDocument(out).toJson(QJsonDocument::Compact).constData());
    return 0;
}
