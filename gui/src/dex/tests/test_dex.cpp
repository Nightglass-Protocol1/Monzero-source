#include "../DexWalletKeyRing.h"
#include "../DexSolana.h"
#include "../DexDeployment.h"
#include "../DexWalletDerivedKeys.h"
#include "../DexTradeKeyStore.h"
#include "../DexRiskControl.h"
#include "../LightWalletProfile.h"
#include "../DexTradeFolders.h"
#include "../LitecoinAppConfig.h"
#include <sodium.h>
#include "../BchRefundWalletJob.h"
#include "BchPublicationRepairTestFixture.h"
#include "BchPunishmentWorkerTestFixture.h"
#include "BchRefundWalletWorkerTestFixture.h"
#include "../DexEngine.h"
#include "../EvmMarketJob.h"
#include "../DirectMarketJob.h"
#include "../BtcTradeSetup.h"
#include "../BtcMarketJob.h"
#include "../LitecoinAppConfig.h"
#include "btc_kit_vectors.h"
#include "../OfferIdentity.h"
#include "../LightWalletHelperUpgrade.h"
#include "../LitecoinLightJob.h"
#include "../LitecoinLightFundingContext.h"
#include "../LitecoinLightFundingSetup.h"
#include "../LitecoinLightFundingJob.h"
#include "../BchLightFundingSetup.h"
#include "BchAdmissionTestFixture.h"
#include "BchLightEngineProbe.h"
#include "BchCancellationTestFixture.h"
#include "LitecoinAppFixture.h"
#include "../OfferIdentityStore.h"
#include "../LitecoinJournalJob.h"
#include "../LitecoinReservationJob.h"
#include "../LitecoinNegotiationSession.h"
#include "../LitecoinPeerStartup.h"
#include "../PrivateQuoteServer.h"
#include <QSslKey>
#include <QJsonArray>
#include "../DexUtils.h"
#include "../OfferBookStore.h"
#include "../NativeFeePreviewReceiver.h"
#include "../NativeRecoveryJob.h"
#include "../NativeFeePreviewController.h"
#include "../NativeFeePreviewJob.h"
#include "../SwapWalletRpcProcess.h"
#include "../DexWalletService.h"
#include "../NativeWalletControlJob.h"
#include "../SwapWalletSession.h"
#include "../BackendExecutable.h"
#include "../NativeQuoteCoordinator.h"
#include <QDir>
#include <QSaveFile>
#include <QSettings>
#include <QTimer>
#include <QLockFile>
#include <QFile>
#include <QThread>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QScopeGuard>
#include <QDateTime>
#include <QThreadPool>
#include <QSignalSpy>
#include <QCoreApplication>
#include <QTest>
#include <QUuid>
#include <functional>

#include "../DexWebBridge.h"
#include <QTcpSocket>
// A stand-in engine for the web bridge: the properties the bridge reads, the calls it may make
// The GUI's Wallet as the DEX reads it (address, view-only, hardware, secret spend key)
class FakeXmzWallet : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool viewOnly MEMBER viewOnly)
    Q_PROPERTY(QString secretSpendKey MEMBER spendKey)
public:
    bool viewOnly=false,hardware=false;
    QString spendKey,primary;
    Q_INVOKABLE QString address(quint32 account,quint32 index) const {return account==0 && index==0 ? primary : QString();}
    Q_INVOKABLE bool isHwBacked() const {return hardware;}
};
class FakeBridgeEngine : public QObject {
    Q_OBJECT
    Q_PROPERTY(QVariantMap dexWalletStatus READ wallet NOTIFY dexWalletChanged)
    Q_PROPERTY(QVariantMap evmTradeStatus READ trade NOTIFY evmTradeChanged)
    Q_PROPERTY(QVariantMap evmMarketStatus READ markets NOTIFY evmMarketChanged)
    Q_PROPERTY(QVariantMap directMarketStatus READ direct NOTIFY directMarketChanged)
public:
    QVariantMap directState{{"configured",true},{"keys",true},{"mine",QVariantList{}},{"listings",QVariantList{}},{"pairs",QStringList{"BNB/ETH"}}};
    QStringList calls;
    QVariantMap wallet() const {return {{"state","ready"},{"keysReady",true}};}
    QVariantMap trade() const {return {};}
    QVariantMap markets() const {return {};}
    QVariantMap direct() const {return directState;}
    void setDirect(const QVariantMap &d) {directState=d;emit directMarketChanged();}
    Q_INVOKABLE bool refreshDirectOffers() {calls<<"refresh";return true;}
    Q_INVOKABLE bool postDirectOffer(int g,const QString &ga,int w,const QString &wa,int hours) {calls<<QString("post %1 %2 %3 %4 %5").arg(g).arg(ga).arg(w).arg(wa).arg(hours);return true;}
    Q_INVOKABLE bool takeDirectOffer(const QString &id) {calls<<"take "+id;return true;}
    Q_INVOKABLE bool cancelDirectOffer(const QString &folder) {calls<<"cancel "+folder;return true;}
    Q_INVOKABLE bool payoutDirectTrade(const QString &folder,const QString &to) {calls<<"payout "+folder+" "+to;return true;}
    Q_INVOKABLE bool approveDirectTrade(const QString &folder,const QString &c) {calls<<"approve "+folder+" "+c;return true;}
signals:
    void dexWalletChanged();
    void evmTradeChanged();
    void evmMarketChanged();
    void directMarketChanged();
};

class DexEngineTest : public QObject
{
    Q_OBJECT
private slots:
    void litecoinDeploymentStageIsExplicitAndExclusive() {
        DexDeployment::resetForTesting();
        QCOMPARE(DexDeployment::litecoinNetwork(),QString("ltc-regtest"));QCOMPARE(DexDeployment::litecoinLightNetwork(),QString("regtest"));
        QVERIFY(DexDeployment::litecoinNetworkAllowed("ltc-regtest"));
        for (const auto &other:{"ltc-testnet","ltc-mainnet","","LTC-REGTEST"}) QVERIFY(!DexDeployment::litecoinNetworkAllowed(other));
        for (const auto &bad:{"mainnet","main","ltc-testnet","","Testnet"}) QVERIFY(!DexDeployment::selectLitecoinStage(bad));
        QVERIFY(DexDeployment::selectLitecoinStage("testnet"));
        QCOMPARE(DexDeployment::litecoinNetwork(),QString("ltc-testnet"));QCOMPARE(DexDeployment::litecoinLightNetwork(),QString("test"));
        QVERIFY(DexDeployment::litecoinNetworkAllowed("ltc-testnet"));
        QVERIFY(!DexDeployment::litecoinNetworkAllowed("ltc-regtest"));QVERIFY(!DexDeployment::litecoinNetworkAllowed("ltc-mainnet"));
        QVERIFY(!DexDeployment::selectLitecoinStage("regtest")); // locked after first selection
        QCOMPARE(DexDeployment::litecoinNetwork(),QString("ltc-testnet"));
        DexDeployment::resetForTesting();DexDeployment::lockLitecoinStage();
        QVERIFY(!DexDeployment::selectLitecoinStage("testnet"));QCOMPARE(DexDeployment::litecoinNetwork(),QString("ltc-regtest"));
        // Configurations bound to the other network are refused end to end.
        QTemporaryDir root;QVERIFY(root.isValid());const QString wallet=root.filePath("wallet.json");
        {QFile f(wallet);QVERIFY(f.open(QIODevice::WriteOnly));f.write("{}");QVERIFY(f.setPermissions(QFile::ReadOwner|QFile::WriteOwner));}
        const auto trade=QUuid::createUuid().toString(QUuid::WithoutBraces);
        QJsonObject context{{"schema","monzero-private-ltc-light-dex-v1"},{"tradeId",trade},{"metadataDirectory",root.path()},
            {"snapshotDirectory",root.path()},{"pins",QJsonArray{}},{"policy",QJsonObject{{"ltc_network","ltc-testnet"}}}};
        const auto path=LitecoinLightFundingSetup::retain(context,wallet);QVERIFY(!path.isEmpty());
        LitecoinLightFundingJob job;const auto helper=QCoreApplication::applicationFilePath();
        const auto digest=QString::fromLatin1(QCryptographicHash::hash(read(helper),QCryptographicHash::Sha256).toHex());
        QVERIFY(!job.configure(path,helper,digest));
        DexDeployment::resetForTesting();
    }
    void bitcoinMainnetStageUsesRealIdentitiesAndNeverMixesNetworks() {
        DexDeployment::resetForTesting();
        const auto realXmz=DexDeployment::xmzMainnetGenesis();const auto otherXmz=QString(64,'a');
        // Local regtest keeps its private XMZ chain (which reports mainnet); empty values never pass.
        QVERIFY(!DexDeployment::mainnetStage());
        QVERIFY(DexDeployment::xmzNetworkAllowed("xmz-mainnet",otherXmz));QVERIFY(DexDeployment::xmzNetworkAllowed("xmz-fakechain",otherXmz));
        QVERIFY(!DexDeployment::xmzNetworkAllowed("",otherXmz));QVERIFY(!DexDeployment::xmzNetworkAllowed("xmz-mainnet",""));
        // Public test networks never take real XMZ, by name or by genesis.
        QVERIFY(DexDeployment::selectLitecoinStage("btc-signet"));
        QVERIFY(DexDeployment::xmzNetworkAllowed("xmz-testnet",otherXmz));
        QVERIFY(!DexDeployment::xmzNetworkAllowed("xmz-mainnet",otherXmz));QVERIFY(!DexDeployment::xmzNetworkAllowed("xmz-testnet",realXmz));
        DexDeployment::resetForTesting();
        QVERIFY(DexDeployment::selectLitecoinStage("btc-mainnet"));
        QVERIFY(DexDeployment::mainnetStage());QVERIFY(DexDeployment::bitcoinStage());QVERIFY(!DexDeployment::publicTestStage());
        QCOMPARE(DexDeployment::litecoinNetwork(),QString("btc-mainnet"));QCOMPARE(DexDeployment::litecoinLightNetwork(),QString("main"));
        QCOMPARE(DexDeployment::litecoinLightCoin(),QString("btc"));QCOMPARE(DexDeployment::swapCoinName(),QString("Bitcoin"));
        QCOMPARE(DexDeployment::litecoinGenesis(),QString("000000000019d6689c085ae165831e934ff763ae46a2a6c172b3f1b60a8ce26f"));
        QVERIFY(DexDeployment::litecoinNetworkAllowed("btc-mainnet"));
        for (const auto &other:{"btc-signet","btc-testnet4","btc-regtest","ltc-testnet","ltc-regtest"}) QVERIFY(!DexDeployment::litecoinNetworkAllowed(other));
        QVERIFY(DexDeployment::xmzNetworkAllowed("xmz-mainnet",realXmz));
        QVERIFY(!DexDeployment::xmzNetworkAllowed("xmz-mainnet",otherXmz));
        for (const auto &other:{"xmz-testnet","xmz-stagenet","xmz-fakechain",""}) QVERIFY(!DexDeployment::xmzNetworkAllowed(other,realXmz));
        QVERIFY(!DexDeployment::selectLitecoinStage("btc-signet"));
        QCOMPARE(LitecoinJournalProtocol::bech32Prefix("btc-mainnet"),QString("bc1"));
        QVERIFY(LightWalletProfile::networkAllowed("btc","main"));QCOMPARE(LightWalletProfile::witnessPrefix("btc","main"),QString("bc"));
        QCOMPARE(LightWalletProfile::receivePath("btc","main",0),QString("84'/0'/0'/0/"));
        // Mainnet always needs a signed control document before a new trade starts.
        DexRiskControl control;control.setNetwork("btc-mainnet");
        QVERIFY(control.status().value("controlRequired").toBool());
        QVERIFY(!control.refusal(QUuid::createUuid().toString(QUuid::WithoutBraces),1,1).isEmpty());
        DexDeployment::resetForTesting();
    }
    void litecoinMainnetStageUsesRealIdentities() {
        DexDeployment::resetForTesting();
        const auto realXmz=DexDeployment::xmzMainnetGenesis();const auto otherXmz=QString(64,'a');
        QVERIFY(DexDeployment::selectLitecoinStage("ltc-mainnet"));
        QVERIFY(DexDeployment::mainnetStage());QVERIFY(!DexDeployment::bitcoinStage());QVERIFY(!DexDeployment::publicTestStage());
        QCOMPARE(DexDeployment::litecoinNetwork(),QString("ltc-mainnet"));QCOMPARE(DexDeployment::litecoinLightNetwork(),QString("main"));
        QCOMPARE(DexDeployment::litecoinLightCoin(),QString("ltc"));QCOMPARE(DexDeployment::swapCoinName(),QString("Litecoin"));
        QCOMPARE(DexDeployment::litecoinGenesis(),QString("12a765e31ffd4059bada1e25190f6e98c99d9714d334efa41a195a7e7e04bfe2"));
        QVERIFY(DexDeployment::litecoinNetworkAllowed("ltc-mainnet"));
        for (const auto &other:{"btc-mainnet","ltc-testnet","ltc-regtest","btc-signet"}) QVERIFY(!DexDeployment::litecoinNetworkAllowed(other));
        QVERIFY(DexDeployment::xmzNetworkAllowed("xmz-mainnet",realXmz));
        QVERIFY(!DexDeployment::xmzNetworkAllowed("xmz-mainnet",otherXmz));
        for (const auto &other:{"xmz-testnet","xmz-stagenet","xmz-fakechain",""}) QVERIFY(!DexDeployment::xmzNetworkAllowed(other,realXmz));
        QCOMPARE(LitecoinJournalProtocol::bech32Prefix("ltc-mainnet"),QString("ltc1"));
        QVERIFY(LightWalletProfile::networkAllowed("ltc","main"));QCOMPARE(LightWalletProfile::witnessPrefix("ltc","main"),QString("ltc"));
        QCOMPARE(LightWalletProfile::receivePath("ltc","main",0),QString("84'/2'/0'/0/"));
        // Litecoin mainnet, like Bitcoin mainnet, always needs a signed control document before a new trade.
        DexRiskControl control;control.setNetwork("ltc-mainnet");
        QVERIFY(control.status().value("controlRequired").toBool());
        QVERIFY(!control.refusal(QUuid::createUuid().toString(QUuid::WithoutBraces),1,1).isEmpty());
        DexDeployment::resetForTesting();
    }
    void bitcoinDeploymentStagesUseBitcoinIdentities() {
        DexDeployment::resetForTesting();
        QCOMPARE(DexDeployment::litecoinLightCoin(),QString("ltc"));QVERIFY(!DexDeployment::bitcoinStage());
        for (const auto &bad:{"btc-testnet","bitcoin","BTC-REGTEST","btc-testnet3","btc-main","mainnet"}) QVERIFY(!DexDeployment::selectLitecoinStage(bad));
        QVERIFY(DexDeployment::selectLitecoinStage("btc-regtest"));
        QVERIFY(DexDeployment::bitcoinStage());QVERIFY(!DexDeployment::publicTestStage());
        QCOMPARE(DexDeployment::litecoinNetwork(),QString("btc-regtest"));QCOMPARE(DexDeployment::litecoinLightNetwork(),QString("regtest"));
        QCOMPARE(DexDeployment::litecoinLightCoin(),QString("btc"));QCOMPARE(DexDeployment::swapCoinName(),QString("Bitcoin"));
        QCOMPARE(DexDeployment::litecoinGenesis(),QString("0f9188f13cb7b2c71f2a335e3a4fc328bf5beb436012afca590b1a11466e2206"));
        QVERIFY(DexDeployment::litecoinNetworkAllowed("btc-regtest"));QVERIFY(!DexDeployment::litecoinNetworkAllowed("ltc-regtest"));
        QVERIFY(!DexDeployment::selectLitecoinStage("regtest"));
        DexDeployment::resetForTesting();
        QVERIFY(DexDeployment::selectLitecoinStage("btc-testnet4"));QVERIFY(DexDeployment::publicTestStage());
        QCOMPARE(DexDeployment::litecoinNetwork(),QString("btc-testnet4"));QCOMPARE(DexDeployment::litecoinLightNetwork(),QString("testnet4"));
        QCOMPARE(DexDeployment::litecoinGenesis(),QString("00000000da84f2bafbbc53dee25a72ae507ff4914b867c565be350b0da8bf043"));
        QVERIFY(LitecoinPeerStartup::addressAllowed("connect",QHostAddress(QString("192.0.2.1"))));
        // Address prefixes are bound to the quoted chain.
        QCOMPARE(LitecoinJournalProtocol::bech32Prefix("btc-testnet4"),QString("tb1"));
        QCOMPARE(LitecoinJournalProtocol::bech32Prefix("btc-regtest"),QString("bcrt1"));
        QCOMPARE(LitecoinJournalProtocol::bech32Prefix("btc-mainnet"),QString("bc1"));
        QVERIFY(LitecoinJournalProtocol::bech32Prefix("btc-testnet").isEmpty());
        QVERIFY(LitecoinJournalProtocol::witnessAddress("tb1q"+QString(58,'q'),"btc-testnet4","q[02-9ac-hj-np-z]{58}"));
        QVERIFY(!LitecoinJournalProtocol::witnessAddress("tltc1q"+QString(58,'q'),"btc-testnet4","q[02-9ac-hj-np-z]{58}"));
        QVERIFY(LightWalletProfile::networkAllowed("btc","testnet4"));QVERIFY(!LightWalletProfile::networkAllowed("ltc","testnet4"));
        QCOMPARE(LightWalletProfile::witnessPrefix("btc","testnet4"),QString("tb"));
        QCOMPARE(LightWalletProfile::receivePath("btc","testnet4",0),QString("84'/1'/0'/0/"));
        // Risk limits treat Bitcoin regtest like Litecoin regtest and name the chain.
        DexRiskControl control;control.setNetwork("btc-regtest");
        QVERIFY(control.refusal(QUuid::createUuid().toString(QUuid::WithoutBraces),1,1).isEmpty());
        QVERIFY(!control.status().value("controlRequired").toBool());
        control.setNetwork("btc-testnet4");QVERIFY(control.status().value("controlRequired").toBool());
        // Signet: a second public Bitcoin test network, sharing testnet4's "tb" prefix
        // but never its genesis, quote name or light-network name.
        DexDeployment::resetForTesting();
        QVERIFY(DexDeployment::selectLitecoinStage("btc-signet"));
        QVERIFY(DexDeployment::publicTestStage());QVERIFY(DexDeployment::bitcoinStage());
        QCOMPARE(DexDeployment::litecoinNetwork(),QString("btc-signet"));QCOMPARE(DexDeployment::litecoinLightNetwork(),QString("signet"));
        QCOMPARE(DexDeployment::litecoinGenesis(),QString("00000008819873e925422c1ff0f99f7cc9bbb232af63a077a480a3633bee1ef6"));
        QVERIFY(DexDeployment::litecoinNetworkAllowed("btc-signet"));QVERIFY(!DexDeployment::litecoinNetworkAllowed("btc-testnet4"));
        QCOMPARE(LitecoinJournalProtocol::bech32Prefix("btc-signet"),QString("tb1"));
        QVERIFY(LightWalletProfile::networkAllowed("btc","signet"));QVERIFY(!LightWalletProfile::networkAllowed("ltc","signet"));
        QVERIFY(!LightWalletProfile::networkAllowed("doge","signet"));
        QCOMPARE(LightWalletProfile::witnessPrefix("btc","signet"),QString("tb"));
        control.setNetwork("btc-signet");QVERIFY(control.status().value("controlRequired").toBool());
        DexDeployment::resetForTesting();
    }
    void litecoinPeerAddressesFollowTheStage() {
        using A=QHostAddress;
        const auto allowed=[](const char *mode,const char *address){return LitecoinPeerStartup::addressAllowed(mode,A(QString(address)));};
        DexDeployment::resetForTesting();  // regtest: local peers only
        QVERIFY(allowed("listen","127.0.0.1"));QVERIFY(allowed("connect","127.0.0.1"));QVERIFY(allowed("connect","::1"));
        for (const auto *address:{"192.0.2.1","10.0.0.5","0.0.0.0","::"}) {QVERIFY(!allowed("listen",address));QVERIFY(!allowed("connect",address));}
        QVERIFY(DexDeployment::selectLitecoinStage("testnet"));  // testnet: our own other machines
        QVERIFY(allowed("connect","192.0.2.1"));QVERIFY(allowed("listen","192.0.2.1"));QVERIFY(allowed("connect","2001:db8::1"));
        QVERIFY(allowed("listen","0.0.0.0"));QVERIFY(allowed("listen","::"));
        QVERIFY(!allowed("connect","0.0.0.0"));QVERIFY(!allowed("connect","::"));
        for (const auto *address:{"224.0.0.1","255.255.255.255","ff02::1","not-an-address",""}) {QVERIFY(!allowed("listen",address));QVERIFY(!allowed("connect",address));}
        QVERIFY(allowed("connect","127.0.0.1"));
        DexDeployment::resetForTesting();
    }
    void riskControlKillSwitchAndCaps() {
        QVERIFY(sodium_init()>=0);
        unsigned char pk[crypto_sign_PUBLICKEYBYTES],sk[crypto_sign_SECRETKEYBYTES];crypto_sign_keypair(pk,sk);
        unsigned char otherPk[crypto_sign_PUBLICKEYBYTES],otherSk[crypto_sign_SECRETKEYBYTES];crypto_sign_keypair(otherPk,otherSk);
        const qint64 now=1800000000;
        auto document=[&](QJsonObject changes,const unsigned char *key){
            QJsonObject payload{{"schema","monzero-dex-control-v1"},{"network","ltc-testnet"},{"sequence",1},{"issuedAt",double(now-60)},
                {"expiresAt",double(now+86400)},{"newTradesEnabled",true},{"maxLtcAtomsPerTrade","100000000"},
                {"maxXmzAtomsPerTrade","50000000000000"},{"maxLtcAtomsPerDay","250000000"}};
            for (auto it=changes.begin();it!=changes.end();++it) {if (it.value()==QJsonValue("__remove__")) payload.remove(it.key());else payload[it.key()]=it.value();}
            const auto body=QJsonDocument(payload).toJson(QJsonDocument::Compact);
            QByteArray message("monzero-dex-control-v1");message.append('\0');message+=body;
            QByteArray signature(crypto_sign_BYTES,'\0');
            crypto_sign_detached(reinterpret_cast<unsigned char *>(signature.data()),nullptr,reinterpret_cast<const unsigned char *>(message.constData()),message.size(),key);
            return QJsonDocument(QJsonObject{{"payload",QString::fromUtf8(body)},{"signature",QString::fromLatin1(signature.toHex())}}).toJson(QJsonDocument::Compact);
        };
        const QString t1="11111111-1111-4111-8111-111111111111",t2="22222222-2222-4222-8222-222222222222",t3="33333333-3333-4333-8333-333333333333";
        QTemporaryDir root;QVERIFY(root.isValid());
        {
            DexRiskControl regtest;QVERIFY(regtest.refusal(t1,1,1,now).isEmpty()); // local regtest: nothing to enforce
            QVERIFY(regtest.recordStart(t1,1,now));
            DexRiskControl unledgered;unledgered.setNetwork("ltc-testnet");
            QVERIFY(!unledgered.refusal(t1,1,1,now).isEmpty());QVERIFY(!unledgered.recordStart(t1,1,now)); // no ledger configured
            QVERIFY(regtest.setLedgerFile(root.filePath("regtest.json")));
            QVERIFY(regtest.refusal(t1,~0ULL,~0ULL,now).isEmpty()); // local regtest needs no operator document
            QVERIFY(!regtest.refusal("not-a-trade",1,1,now).isEmpty());
        }
        DexRiskControl control;control.setNetwork("ltc-testnet");QVERIFY(control.setLedgerFile(root.filePath("ledger.json")));
        QVERIFY(!control.refusal(t1,1,1,now).isEmpty()); // fail closed without a document
        QVERIFY(!control.acceptControlDocument(document({},sk),now)); // no key yet
        QVERIFY(!control.setPublicKey("xyz"));
        QVERIFY(control.setPublicKey(QString::fromLatin1(QByteArray(reinterpret_cast<const char *>(pk),32).toHex())));
        QVERIFY(!control.acceptControlDocument(document({},otherSk),now));
        QVERIFY(!control.acceptControlDocument(document({{"network","ltc-mainnet"}},sk),now));
        QVERIFY(!control.acceptControlDocument(document({{"expiresAt",double(now-1)}},sk),now));
        QVERIFY(!control.acceptControlDocument(document({{"expiresAt",double(now+40*86400)}},sk),now));
        QVERIFY(!control.acceptControlDocument(document({{"issuedAt",double(now+3600)}},sk),now));
        QVERIFY(!control.acceptControlDocument(document({{"extra",1}},sk),now));
        QVERIFY(!control.acceptControlDocument(document({{"maxLtcAtomsPerDay","__remove__"}},sk),now));
        QVERIFY(!control.acceptControlDocument(document({{"maxLtcAtomsPerTrade",100}},sk),now));
        auto tampered=document({},sk);tampered.replace("100000000","900000000");QVERIFY(!control.acceptControlDocument(tampered,now));
        QVERIFY(!control.acceptControlDocument(document({},sk)+" ",now));
        QVERIFY(!control.refusal(t1,1,1,now).isEmpty());
        QVERIFY(control.acceptControlDocument(document({{"sequence",5},{"expiresAt",double(now+10*86400)}},sk),now));
        QVERIFY(control.status().value("controlValid").toBool());
        QVERIFY(control.refusal(t1,100000000,50000000000000,now).isEmpty());
        QVERIFY(!control.refusal(t1,100000001,1,now).isEmpty());
        QVERIFY(!control.refusal(t1,1,50000000000001,now).isEmpty());
        QVERIFY(control.recordStart(t1,100000000,now));QVERIFY(control.recordStart(t1,100000000,now)); // idempotent
        QVERIFY(control.recordStart(t2,100000000,now+10));
        QVERIFY(!control.refusal(t3,50000001,1,now+20).isEmpty()); // 24 h cap 250,000,000
        QVERIFY(control.refusal(t3,50000000,1,now+20).isEmpty());
        QVERIFY(control.refusal(t3,100000000,1,now+86400+11).isEmpty()); // window rolled
        // Kill switch: replay of an older "enabled" document is ignored.
        QVERIFY(control.acceptControlDocument(document({{"sequence",6},{"newTradesEnabled",false}},sk),now));
        QVERIFY(!control.refusal(t3,1,1,now).isEmpty());
        QVERIFY(!control.status().value("newTradesEnabled").toBool());
        QVERIFY(!control.acceptControlDocument(document({{"sequence",5}},sk),now));
        QVERIFY(!control.refusal(t3,1,1,now).isEmpty());
        {   // "No limit" documents: numbers longer than 64 bits (USDT on BNB Chain has 18 decimals)
            DexRiskControl open;open.setNetwork("ltc-testnet");QVERIFY(open.setLedgerFile(root.filePath("open.json")));
            QVERIFY(open.setPublicKey(QString::fromLatin1(QByteArray(reinterpret_cast<const char *>(pk),32).toHex())));
            QVERIFY(open.acceptControlDocument(document({{"maxLtcAtomsPerTrade","1000000000000000000000000000000"},
                {"maxLtcAtomsPerDay","1000000000000000000000000000000"},{"maxXmzAtomsPerTrade","9999999999999999999"}},sk),now));
            QVERIFY(open.refusal(t1,~0ULL,9999999999999999999ULL,now).isEmpty());
            QVERIFY(open.recordStart(t1,~0ULL,now));
            QVERIFY(!open.acceptControlDocument(document({{"sequence",2},{"maxLtcAtomsPerDay","1"+QString(78,'0')}},sk),now)); // over 78 digits
        }
        QVERIFY(control.refusal(t1,100000000,1,now).isEmpty()); // started trade can always resume
        QVERIFY(!control.refusal(t3,1,1,now+86400+1).isEmpty()); // expired document pauses new trades
        // Unreadable ledger pauses new trades instead of resetting limits.
        QVERIFY(control.acceptControlDocument(document({{"sequence",7}},sk),now));
        QVERIFY(save(root.filePath("ledger.json"),"{broken"));
        QVERIFY(!control.refusal(t3,1,1,now).isEmpty());QVERIFY(!control.recordStart(t3,1,now));
        QCOMPARE(read(root.filePath("ledger.json")),QByteArray("{broken"));
        sodium_memzero(sk,sizeof sk);sodium_memzero(otherSk,sizeof otherSk);
    }
    // The EVM kill switch / caps (DexEngine::approveEvmTrade) use a DexRiskControl on a
    // bnb-mainnet document. Confirm the control mechanism works on an EVM network: a signed
    // document enforces caps, an in-flight trade is never blocked after a stop, and error text
    // names the right coin.
    // The app and the trade kit (relay_market.py) must read each other's offers, letters and
    // signatures: vectors made by the kit, checked here; and the app's own round trip.
    void btcTradeSetupInteroperatesWithTheKit() {
        const auto v=QJsonDocument::fromJson(QByteArray(BtcKitVectors)).object();
        const auto signedListing=v.value("signed").toObject();
        QCOMPARE(BtcTradeSetup::canonical(signedListing.value("listing").toObject()),v.value("canonicalListing").toString().toUtf8());
        QVERIFY(!BtcTradeSetup::checkListing(signedListing).isEmpty());
        QVERIFY(BtcTradeSetup::checkListing(signedListing,1800003600).isEmpty());   // expired then
        auto tampered=signedListing;auto l=tampered.value("listing").toObject();l.insert("coin","200001");tampered.insert("listing",l);
        QVERIFY(BtcTradeSetup::checkListing(tampered).isEmpty());
        const auto secret=QByteArray::fromHex(v.value("mailboxSecret").toString().toLatin1());
        QCOMPARE(BtcTradeSetup::open(secret,QByteArray::fromHex(v.value("sealed").toString().toLatin1())),v.value("plain").toString().toUtf8());
        const auto terms=v.value("terms").toString().toUtf8();
        QVERIFY(!BtcTradeSetup::parseTerms(terms).isEmpty());
        const auto pub=QByteArray::fromHex(v.value("publicKey").toString().toLatin1()),sig=QByteArray::fromHex(v.value("termsSignature").toString().toLatin1());
        QVERIFY(BtcTradeSetup::verifyTerms(terms,"xmz",pub,sig));
        QVERIFY(!BtcTradeSetup::verifyTerms(terms,"ltc",pub,sig));   // the role is part of what is signed
        // Our own letters: only the recipient opens them
        QByteArray other(32,'\x05');
        const auto sealed=BtcTradeSetup::seal(BtcTradeSetup::mailboxPublic(secret),"hello");
        QCOMPARE(BtcTradeSetup::open(secret,sealed),QByteArray("hello"));
        QVERIFY(BtcTradeSetup::open(other,sealed).isEmpty());
        // Our own offers sign and check
        OfferIdentity identity;
        auto mine=signedListing.value("listing").toObject();mine.insert("makerKey",QString::fromLatin1(identity.publicKey().toHex()));
        const QJsonObject ours{{"listing",mine},{"signature",QString::fromLatin1(identity.signSwapOffer(BtcTradeSetup::canonical(mine)).toHex())}};
        QVERIFY(!BtcTradeSetup::checkListing(ours).isEmpty());
    }
    // An app and a trade kit agree a BTC trade through a live relay, in both directions: same signed
    // quote on both sides, and the app's folder passes the trade setup review. Needs
    // MONZERO_TEST_RELAY (a relay serving btc-regtest), MONZERO_TEST_KIT (trade_kit.py),
    // MONZERO_TEST_KIT_PYTHON (with PyNaCl) and MONZERO_TEST_JOURNAL_HELPER.
    void btcOffersBetweenTheAppAndTheKit_data() {
        QTest::addColumn<QString>("network");
        QTest::newRow("BTC/XMZ") << QString("btc-regtest");
        QTest::newRow("LTC/XMZ") << QString("ltc-regtest");
    }
    void btcOffersBetweenTheAppAndTheKit() {
        QFETCH(QString,network);
        const auto relay=qEnvironmentVariable("MONZERO_TEST_RELAY"),kitPath=qEnvironmentVariable("MONZERO_TEST_KIT");
        const auto python=qEnvironmentVariable("MONZERO_TEST_KIT_PYTHON"),helper=qEnvironmentVariable("MONZERO_TEST_JOURNAL_HELPER");
        if (relay.isEmpty() || kitPath.isEmpty() || python.isEmpty() || helper.isEmpty()) QSKIP("set MONZERO_TEST_RELAY, MONZERO_TEST_KIT, MONZERO_TEST_KIT_PYTHON and MONZERO_TEST_JOURNAL_HELPER");
        QTemporaryDir dir;QVERIFY(dir.isValid());const auto root=dir.path();
        if (qEnvironmentVariableIsSet("MONZERO_TEST_KEEP")) {dir.setAutoRemove(false);qWarning("kept %s",qPrintable(root));}
        // The Bitcoin regtest stage, as an app trading BTC there runs; the default stage afterwards
        DexDeployment::resetForTesting();QVERIFY(DexDeployment::selectLitecoinStage(network=="ltc-regtest" ? QStringLiteral("regtest") : network));
        const auto restore=qScopeGuard([]{DexDeployment::resetForTesting();DexDeployment::lockLitecoinStage();});
        const QString xmzGenesis(64,'1'),btcGenesis=DexDeployment::litecoinGenesis();
        auto env=QProcessEnvironment::systemEnvironment();env.insert("MONZERO_KIT_PASSPHRASE","kit test passphrase 1");
        const auto kit=[&](const QStringList &args,int timeoutMs=120000){
            QProcess p;p.setProcessEnvironment(env);p.setProcessChannelMode(QProcess::MergedChannels);
            p.start(python,QStringList{"-I",kitPath}+args);
            const bool done=p.waitForFinished(timeoutMs);
            const auto out=p.readAll();
            if (!done || p.exitCode()!=0) qWarning("kit %s: %s",qPrintable(args.join(' ')),out.constData());
            return done && p.exitCode()==0 ? out : QByteArray();
        };
        auto write=[](const QString &path,const QByteArray &data){QFile f(path);return f.open(QIODevice::WriteOnly) && f.setPermissions(QFileDevice::ReadOwner|QFileDevice::WriteOwner) && f.write(data)==data.size();};
        const QJsonObject policy{{"ltc_network",network},{"xmz_network","xmz-mainnet"},{"xmz_genesis",xmzGenesis},{"ltc_confirmations",1},
            {"xmz_confirmations",10},{"cancel_blocks",36},{"punish_blocks",10},{"maximum_ltc_atoms",1000000000},{"maximum_xmz_atoms",qint64(200000000000)},
            {"maximum_ltc_funding_fee",100000},{"maximum_ltc_recovery_fee",20000},{"maximum_xmz_fee",qint64(10000000000)},{"minimum_ltc_output",100000},
            {"minimum_relay_fee_atoms_per_kb",1000}};
        QJsonObject params;
        for (const auto &f:BtcTradeSetup::fields()) params.insert(f,"1");
        for (const auto &f:{"schema","quoteId","swapId","ltcFunder","xmzFunder","appFeeXmzAtoms","ltcAtoms","xmzAtoms","expiresAt"}) params.remove(f);
        params.insert("ltcNetwork",network);params.insert("xmzNetwork","xmz-mainnet");params.insert("xmzGenesis",xmzGenesis);
        params.insert("ltcGenesis",btcGenesis);
        params.insert("ltcConfirmations","1");params.insert("xmzConfirmations","10");params.insert("cancelBlocks","36");params.insert("punishBlocks","10");
        const QJsonObject addresses{{"ltcPayout","bcrt1qmaker"},{"xmzRefund","Kmaker"},{"ltcRefund","bcrt1qtaker"},{"xmzPayout","Ktaker"}};
        for (auto it=addresses.begin();it!=addresses.end();++it) params.insert(it.key(),it.value());
        const QJsonObject local{{"litecoin",QJsonObject{{"light",QJsonObject{{"servers",QJsonArray{QJsonObject{{"host","one.example"},{"port",50002}},
            QJsonObject{{"host","two.example"},{"port",50002}}}},{"maximumTipAge",5400}}}}},{"xmz",QJsonObject{{"daemonPort",1},{"claimWalletPort",2},
            {"claimLoginFile",root+"/login"},{"sourceWalletPort",3},{"sourceLoginFile",root+"/login"},{"sourceAddress","Ksource"},
            {"observerWalletPort",4},{"observerLoginFile",root+"/login"},{"walletPasswordFile",root+"/password"}}}};
        QVERIFY(write(root+"/market.json",QJsonDocument(QJsonObject{{"schema","monzero-private-btc-market-v1"},{"network",network},
            {"relays",QJsonArray{relay}},{"tradesDir",root+"/app-trades"},{"journalHelper",helper},{"local",local},{"params",params},{"policy",policy}}).toJson(QJsonDocument::Compact)));
        BtcMarketJob app;QVERIFY(app.configure(root+"/market.json"));
        QSignalSpy agreed(&app,&BtcMarketJob::agreed);
        auto idle=[&]{QTRY_VERIFY_WITH_TIMEOUT(!app.status().value("busy").toBool(),30000);};

        // (A) the kit offers to sell XMZ, the app takes it
        QVERIFY(!kit({"identity","--role","xmz","--dir",root+"/kit-xmz"}).isEmpty());
        QJsonObject kitParams=params;kitParams.remove("ltcRefund");kitParams.remove("xmzPayout");
        QVERIFY(write(root+"/kit-params.json",QJsonDocument(kitParams).toJson()) && write(root+"/policy.json",QJsonDocument(policy).toJson()));
        QVERIFY(!kit({"offer","--dir",root+"/kit-xmz","--relay",relay,"--network",network,"--side","sell-xmz","--btc","200000",
            "--xmz","200000000000","--params",root+"/kit-params.json","--policy",root+"/policy.json","--hours","1"}).isEmpty());
        const auto kitOffer=QJsonDocument::fromJson([&]{QFile f(root+"/kit-xmz/offer.json");f.open(QIODevice::ReadOnly);return f.readAll();}()).object()
            .value("signed").toObject().value("listing").toObject().value("id").toString();
        QProcess serve;serve.setProcessEnvironment(env);serve.setProcessChannelMode(QProcess::MergedChannels);
        serve.start(python,{"-I",kitPath,"serve","--dir",root+"/kit-xmz","--relay",relay,"--wait","120"});
        QVERIFY(app.refreshListings());idle();
        QVERIFY2(app.take(kitOffer),qPrintable(app.status().value("error").toString()));
        for (int i=0;i<60 && agreed.isEmpty();++i) {idle();app.step();idle();QTest::qWait(1000);}
        QCOMPARE(agreed.count(),1);
        QVERIFY(serve.state()==QProcess::NotRunning || serve.waitForFinished(60000));QCOMPARE(serve.exitCode(),0);
        const auto read=[](const QString &path){QFile f(path);f.open(QIODevice::ReadOnly);return f.readAll();};
        // The folder loads as a trade app (every config, the journal and the helper digest), and the
        // signed quote it points at carries both valid signatures. (The trade setup review also
        // checks the chain identities against the app's selected stage, which this test leaves alone.)
        const auto loads=[&](const QString &appPath,const QString &role){
            LitecoinAppConfig config;
            if (!LitecoinAppConfig::load(appPath,config)) return false;
            const auto journal=QJsonDocument::fromJson(config.sources.value(config.journal)).object();
            const auto envelope=QJsonDocument::fromJson(read(journal.value("startQuoteFile").toString())).object();
            const auto payload=envelope.value("payload").toString().toUtf8();const auto terms=BtcTradeSetup::parseTerms(payload);
            return journal.value("role")==role && !terms.isEmpty()
                && BtcTradeSetup::verifyTerms(payload,"ltc",QByteArray::fromHex(terms.value("ltcFunder").toString().toLatin1()),QByteArray::fromHex(envelope.value("ltcSignature").toString().toLatin1()))
                && BtcTradeSetup::verifyTerms(payload,"xmz",QByteArray::fromHex(terms.value("xmzFunder").toString().toLatin1()),QByteArray::fromHex(envelope.value("xmzSignature").toString().toLatin1()));
        };
        const auto appA=agreed.takeFirst().at(0).toString();
        QCOMPARE(read(QFileInfo(appA).dir().path()+"/../start-quote.json"),read(root+"/kit-xmz/trade/start-quote.json"));
        QVERIFY(loads(appA,"litecoin-funder"));
        // And the trade setup review the user sees before starting accepts it
        const auto reviewA=LitecoinAppConfig::review(appA);
        QCOMPARE(reviewA.value("signaturesVerified").toBool(),true);QCOMPARE(reviewA.value("role").toString(),QString("litecoin-funder"));

        // (B) the app offers to sell XMZ, the kit takes it
        QVERIFY(app.post("sell-xmz","300000","100000000000",1));idle();
        QString ourOffer;
        for (const auto &v:app.status().value("mine").toList()) if (v.toMap().value("kind")=="offer") ourOffer=v.toMap().value("id").toString();
        QVERIFY(!ourOffer.isEmpty());
        QVERIFY(!kit({"identity","--role","ltc","--dir",root+"/kit-ltc"}).isEmpty());
        QVERIFY(write(root+"/kit-addresses.json",QJsonDocument(QJsonObject{{"ltcRefund","bcrt1qkit"},{"xmzPayout","Kkit"}}).toJson()));
        QProcess take;take.setProcessEnvironment(env);take.setProcessChannelMode(QProcess::MergedChannels);
        take.start(python,{"-I",kitPath,"take","--dir",root+"/kit-ltc","--relay",relay,"--offer",ourOffer,"--addresses",root+"/kit-addresses.json","--wait","120"});
        for (int i=0;i<90 && agreed.isEmpty();++i) {idle();app.step();idle();QTest::qWait(1000);}
        QCOMPARE(agreed.count(),1);
        QVERIFY(take.state()==QProcess::NotRunning || take.waitForFinished(60000));
        QVERIFY2(take.exitCode()==0,take.readAll().constData());
        const auto appB=agreed.takeFirst().at(0).toString();
        QCOMPARE(read(QFileInfo(appB).dir().path()+"/../start-quote.json"),read(root+"/kit-ltc/trade/start-quote.json"));
        QVERIFY(loads(appB,"native-funder"));
        QCOMPARE(LitecoinAppConfig::review(appB).value("signaturesVerified").toBool(),true);
        const auto termsB=BtcTradeSetup::parseTerms(QJsonDocument::fromJson(read(QFileInfo(appB).dir().path()+"/../start-quote.json")).object().value("payload").toString().toUtf8());
        QCOMPARE(termsB.value("ltcRefund").toString(),QString("bcrt1qkit"));     // the kit taker's own
        QCOMPARE(termsB.value("ltcPayout").toString(),QString("bcrt1qmaker"));   // ours, the maker's
        QCOMPARE(termsB.value("ltcAtoms").toString(),QString("300000"));
    }
    // Offer amounts typed in the app become exact atomic units (no floating point)
    // A take of someone else's offer that the maker never answered can be given up (nothing of it
    // is locked); one the maker refused shows as refused; a matched trade cannot be dropped this way
    void evmMarketTakesCanStopWaitingAndShowRefusals() {
        QTemporaryDir root;QVERIFY(root.isValid());
        const auto trades=root.filePath("trades");QVERIFY(QDir().mkpath(trades));
        auto put=[](const QString &path,const QByteArray &data){QFile f(path);return f.open(QIODevice::WriteOnly) && f.setPermissions(QFileDevice::ReadOwner|QFileDevice::WriteOwner) && f.write(data)==data.size();};
        auto take=[&](const QString &name,char idByte){
            const QJsonObject listing{{"id","0x"+QString(64,QChar(idByte))},{"pair","SOL/XMZ"},{"side","buy-xmz"},{"value","0x11875da0"},{"xmz","700200000000000"},
                {"maker","0x5138775820628775ce6d90b7fee72c854d18cbf6"},{"expiresAt",1795102612.0},{"chainId",501000101.0}};
            const QJsonObject file{{"listing",QJsonObject{{"listing",listing},{"signature","0x00"}}},{"evmFromBlock",1.0},{"sentAt",0.0}};
            QVERIFY(QDir().mkpath(trades+"/"+name));QVERIFY(put(trades+"/"+name+"/take.json",QJsonDocument(file).toJson()));
        };
        take("take-waiting",'a');take("take-refused",'b');take("take-matched",'c');
        QVERIFY(put(trades+"/take-refused/refused","the maker can no longer pay for this offer; it was withdrawn"));
        QVERIFY(put(trades+"/take-matched/journal.json","{}"));
        const auto helper=QCoreApplication::applicationFilePath();
        QFile self(helper);QVERIFY(self.open(QIODevice::ReadOnly));
        const auto digest=QString::fromLatin1(QCryptographicHash::hash(self.readAll(),QCryptographicHash::Sha256).toHex());
        const QJsonObject wallet{{"url","http://127.0.0.1:1"}};
        const QJsonObject config{{"schema","monzero-private-xmz-evm-market-v1"},{"helper",helper},{"helperDigest",digest},{"tradesDir",trades},
            {"evmRpc","http://127.0.0.1:18899"},{"chainId",501000101.0},{"accountIndex",0.0},{"mainWallet",wallet},{"swapWallet",wallet},
            {"relays",QJsonArray{"http://127.0.0.1:2"}}};
        const auto path=root.filePath("market.json");QVERIFY(put(path,QJsonDocument(config).toJson(QJsonDocument::Compact)));
        auto states=[](EvmMarketJob &job){
            QMap<QString,QString> out;
            for (const auto &v:job.status().value("mine").toList()) {const auto m=v.toMap();out.insert(QFileInfo(m.value("folder").toString()).fileName(),m.value("state").toString()+"|"+m.value("detail").toString());}
            return out;
        };
        {
            EvmMarketJob job;QVERIFY(job.configure(path));
            auto s=states(job);
            QCOMPARE(s.value("take-waiting"),QString("open|"));
            QCOMPARE(s.value("take-refused"),QString("refused|the maker can no longer pay for this offer; it was withdrawn"));
            QCOMPARE(s.value("take-matched").section('|',0,0),QString("agreed"));
            QByteArray seed("secret");
            QVERIFY(job.cancel(seed,trades+"/take-waiting"));QVERIFY(seed.isEmpty());
            QVERIFY(QFile::exists(trades+"/take-waiting/abandoned"));
            QCOMPARE(states(job).value("take-waiting"),QString("cancelled|"));
            seed="secret";QVERIFY(!job.cancel(seed,trades+"/take-matched"));QVERIFY(!QFile::exists(trades+"/take-matched/abandoned"));
            seed="secret";QVERIFY(!job.cancel(seed,trades+"/take-refused"));
        }
        // After a restart: still given up, still refused
        EvmMarketJob again;QVERIFY(again.configure(path));
        QCOMPARE(states(again).value("take-waiting"),QString("cancelled|"));
        QCOMPARE(states(again).value("take-refused").section('|',0,0),QString("refused"));
    }
    // A Monero market: the same offers and trades as an XMZ market, with XMR (12 places) as the
    // private coin, its own pair name, the Monero witness nodes on every keyed request
    void xmrMarketPostsAndPricesInMonero() {
        QTemporaryDir root;QVERIFY(root.isValid());
        const auto dir=root.path(),trades=dir+"/xmr-97";
        auto put=[](const QString &path,const QByteArray &data){QFile f(path);return f.open(QIODevice::WriteOnly|QIODevice::Truncate) && f.setPermissions(QFileDevice::ReadOwner|QFileDevice::WriteOwner|QFileDevice::ExeOwner) && f.write(data)==data.size();};
        // 0.5 BNB for 1.5 XMR (SAMPLE values)
        const QJsonObject listing{{"id","0x"+QString(64,'a')},{"pair","BNB/XMR"},{"side","sell-xmz"},{"value","0x6f05b59d3b20000"},{"xmz","1500000000000"},
            {"maker","0x5138775820628775ce6d90b7fee72c854d18cbf6"},{"expiresAt",4000000000.0},{"chainId",97.0},{"minXmz","500000000000"}};
        const auto ok=[](QJsonObject o){o.insert("schema","monzero-xmz-evm-helper-response-v1");o.insert("ok",true);return QJsonDocument(o).toJson(QJsonDocument::Compact);};
        QVERIFY(put(dir+"/resp-listings.json",ok({{"listings",QJsonArray{QJsonObject{{"signed",QJsonObject{{"listing",listing},{"signature","0x00"}}},{"relays",QJsonArray{"r1"}}}}}})));
        QVERIFY(put(dir+"/resp-post.json",ok({{"posted",1}})));
        const auto helper=dir+"/helper";
        QVERIFY(put(helper,QStringLiteral("#!/bin/sh\nreq=$(cat)\nprintf '%s\\n' \"$req\" >> %1/log\n"
            "cmd=$(printf %s \"$req\" | sed -n 's/.*\"command\":\"\\([A-Za-z]*\\)\".*/\\1/p')\n"
            "cat %1/resp-$cmd.json\n").arg(dir).toUtf8()));
        QFile self(helper);QVERIFY(self.open(QIODevice::ReadOnly));
        const auto digest=QString::fromLatin1(QCryptographicHash::hash(self.readAll(),QCryptographicHash::Sha256).toHex());
        const QJsonObject wallet{{"url","http://127.0.0.1:1"}};
        QJsonObject config{{"schema","monzero-private-xmz-evm-market-v1"},{"helper",helper},{"helperDigest",digest},{"tradesDir",trades},
            {"evmRpc","http://127.0.0.1:18546"},{"chainId",97.0},{"accountIndex",0.0},{"mainWallet",wallet},{"swapWallet",wallet},
            {"relays",QJsonArray{"http://127.0.0.1:2"}},{"coin","xmr"},{"witnessDaemons",QJsonArray{"https://node.example:38089","http://127.0.0.1:38081"}}};
        auto write=[&](const QString &name,const QJsonObject &c){
            const auto path=dir+"/"+name;
            if (!put(path,QJsonDocument(c).toJson(QJsonDocument::Compact)) || !QFile::setPermissions(path,QFileDevice::ReadOwner|QFileDevice::WriteOwner)) return QString();
            return path;
        };
        {   // Only Monero besides XMZ, and witness nodes over https (plain http only on this computer)
            auto other=config;other.insert("coin","btc");
            EvmMarketJob a;QVERIFY(!a.configure(write("bad1.json",other)));
            auto plain=config;plain.insert("witnessDaemons",QJsonArray{"http://node.example:38089"});
            EvmMarketJob b;QVERIFY(!b.configure(write("bad2.json",plain)));
        }
        EvmMarketJob job;QVERIFY(job.configure(write("market.json",config)));
        QVERIFY(job.xmr());QCOMPARE(job.privatePlaces(),12);QCOMPARE(job.pairName(),QString("BNB/XMR"));
        auto s=job.status();
        QCOMPARE(s.value("privateCoin").toString(),QString("XMR"));QCOMPARE(s.value("coin").toString(),QString("BNB"));QCOMPARE(s.value("pair").toString(),QString("BNB/XMR"));
        auto idle=[&]{for (int i=0;i<200 && job.status().value("busy").toBool();++i) QTest::qWait(25);};
        QVERIFY(!job.refreshListings("BNB/XMZ"));   // the XMZ book is the other market's
        QVERIFY(job.refreshListings("BNB/XMR"));idle();
        const auto shown=job.status().value("listings").toList();
        QCOMPARE(shown.size(),1);
        const auto l=shown.first().toMap();
        QCOMPARE(l.value("xmz").toString(),QString("1.5"));          // XMR, 12 places
        QCOMPARE(l.value("minXmz").toString(),QString("0.5"));
        QCOMPARE(l.value("coin").toString(),QString("0.5"));
        QCOMPARE(l.value("price").toString(),QString("0.333333"));   // BNB per XMR
        QByteArray seed(32,'\x11');
        QVERIFY(job.post(seed,97,"buy-xmz","500000000000000000","1500000000000",QString(),3600));idle();
        QFile log(dir+"/log");QVERIFY(log.open(QIODevice::ReadOnly));
        const auto lines=log.readAll().split('\n');
        const auto listReq=QJsonDocument::fromJson(lines.at(0)).object(),postReq=QJsonDocument::fromJson(lines.at(1)).object();
        QCOMPARE(listReq.value("pair").toString(),QString("BNB/XMR"));
        QCOMPARE(postReq.value("offer").toObject().value("coin").toString(),QString("xmr"));
        QCOMPARE(postReq.value("offer").toObject().value("pair").toString(),QString("BNB/XMR"));
        QCOMPARE(postReq.value("tick").toObject().value("witnessDaemons").toArray().size(),2);
        QVERIFY(!postReq.contains("xmrMainnet"));   // test networks: never real XMR
        QCOMPARE(job.tradeConfig(trades+"/x").value("witnessDaemons").toArray().size(),2);
        // USDT against XMR on BNB Chain: its own pair name
        auto usdt=config;usdt.insert("chainId",100000097.0);usdt.insert("tradesDir",dir+"/xmr-usdt");
        EvmMarketJob u;
        if (u.configure(write("usdt.json",usdt))) QCOMPARE(u.pairName(),QString("USDT-BSC/XMR"));
        QCOMPARE(EvmMarketJob::priceText("500000000000000000","1500000000000",18,12),QString("0.333333"));
    }
    // A Solana wallet's USDT account, as the helper (and the SPL program) derive it
    void solanaTokenAccountsMatchTheHelper() {
        const QString mint="Es9vMFrzaCERmJfrF4H2FYD4KCoNkY11McCe8BenwNYB";
        const QList<QPair<QString,QString>> vectors{
            {"AKnL4NNf3DGWZJS6cPknBuEGnVsV4A4m5tgebLHaRSZ9","Dp4RoKauD2MxBySV6szUoKNfsBamrkDi1NBt7oXmrHEa"},
            {"9psHE3W85Rix7tHc9Q97UCAHG212HADqBryFhPgCjUgh","CQ2bGwui3MJpgmG1nozp4gHyJThgymcdkTtVJZbdRUti"},
            {"3pYhU9juSMSYob4oMcrsy38HU9PznzofiHs8qxDeWGct","CqMB6zjgrcVj3dnWuGEr276ThAz654uw69nNXUSfifoE"},
            {"7RQth22a5riMzLw1g2Kxdo5HhJszNBgy6YTf4eMoQVy4","GLFGixK1eX7Z8NEq1g1SZQxMddywVJKFVgAU9rvAqD4F"},
            {"2btLJAAb1S3x6hZYdVyAePjqtQYi2ZBSRGy4569RZu8h","3WD9WjzpnctgYDYVC2fNiZMDaPKEN9GtQiJCzcJbN239"}};
        for (const auto &v:vectors) {
            QCOMPARE(DexSolana::tokenAccount(v.first,mint),v.second);
            QCOMPARE(DexSolana::encode(DexSolana::decode(v.first)),v.first);
            QVERIFY(DexSolana::onCurve(DexSolana::decode(v.first)));    // a wallet key is a point
            QVERIFY(!DexSolana::onCurve(DexSolana::decode(v.second)));  // a program address is not
        }
        QVERIFY(DexSolana::decode("0OIl").isEmpty());
        QVERIFY(DexSolana::tokenAccount("short",mint).isEmpty());
        QCOMPARE(DexSolana::encode(QByteArray(32,'\0')),QString(32,'1'));
    }
    // Trading from the user's own wallet: the key is kept per folder, sealed for restarts (opens
    // only with the same trading keys, only in its own folder), inherited by an offer's rest, and
    // wiped with the sealed copy when the folder ends
    void walletKeyRingSealsPerFolder() {
        QTemporaryDir root;QVERIFY(root.isValid());
        const auto a=root.filePath("evm-trades/97/offer-a"),b=root.filePath("evm-trades/97/offer-b"),sol=root.filePath("evm-trades/501000101/take-c");
        for (const auto &d:{a,b,sol}) QVERIFY(QDir().mkpath(d));
        const QByteArray seed=QByteArray(64,'3'),tradeKey=QByteArray(64,'4');
        DexWalletKeys bnb{"BNB","bnb wallet","0x55511132782276b5D14cFa7D6E0C5FA317eFe294",QByteArray(64,'a')};
        DexWalletKeys sk{"SOL","sol wallet","9WzDXwBbmkg8ZTbNMqUxvQRAyrZzDsGYdLVL9zYtAWWM",QByteArray(64,'b')};
        QVERIFY(bnb.valid());QVERIFY(sk.valid());
        {   // junk is refused
            DexWalletKeys bad=bnb;bad.keyHex=QByteArray(63,'a');QVERIFY(!bad.valid());
            bad=bnb;bad.address="9WzDXwBbmkg8ZTbNMqUxvQRAyrZzDsGYdLVL9zYtAWWM";QVERIFY(!bad.valid());
            bad=bnb;bad.network="XMZ";QVERIFY(!bad.valid());
            bad=bnb;bad.keyHex=QByteArray(64,'0');QVERIFY(!bad.valid());
        }
        {
            DexWalletKeyRing ring;
            QVERIFY(!ring.put(a,bnb));                    // no seal key yet: a key that could not survive a restart is not kept
            ring.setSealSeed(seed);
            QVERIFY(ring.put(a,bnb));QVERIFY(ring.put(sol,sk));
            QVERIFY(!ring.put("relative/dir",bnb));
            const QFileInfo sealed(a+"/"+DexWalletKeyRing::SealedName);
            QVERIFY(sealed.exists());
            QCOMPARE(sealed.permissions()&(QFileDevice::ReadGroup|QFileDevice::ReadOther),QFileDevice::Permissions());
            QFile f(sealed.filePath());QVERIFY(f.open(QIODevice::ReadOnly));
            QVERIFY(!f.readAll().contains(QByteArray(64,'a')));   // never in the clear
            // The helper's keys: EVM wallet key as the EVM key; SOL: the trade key names it, the wallet signs
            const auto ek=ring.swapKeys(a,seed,tradeKey);
            QCOMPARE(ek.value("walletKeys").toBool(),true);QCOMPARE(ek.value("evmKeyHex").toString(),QString(64,'a'));QVERIFY(!ek.contains("solKeyHex"));
            const auto sk2=ring.swapKeys(sol,seed,tradeKey);
            QCOMPARE(sk2.value("evmKeyHex").toString(),QString(tradeKey));QCOMPARE(sk2.value("solKeyHex").toString(),QString(64,'b'));
            QVERIFY(ring.swapKeys(b,seed,tradeKey).isEmpty());   // not a wallet folder
            // An offer's rest trades from the same wallet
            QVERIFY(ring.inherit(a,b));QCOMPARE(ring.swapKeys(b,seed,tradeKey).value("evmKeyHex").toString(),QString(64,'a'));
            QCOMPARE(ring.info(a).value("wallet").toString(),QString("bnb wallet"));
            // holds: each wallet once
            QCOMPARE(ring.holds({a,b,sol}).size(),2);
        }
        {   // After a restart: the sealed copies, opened with the same trading keys only
            DexWalletKeyRing other;other.setSealSeed(QByteArray(64,'5'));
            QVERIFY(other.isWalletFolder(a));QVERIFY(other.swapKeys(a,seed,tradeKey).isEmpty());
            DexWalletKeyRing ring;
            ring.scan(root.filePath("evm-trades"));
            QCOMPARE(ring.folders().size(),3);
            QCOMPARE(ring.info(a).value("address").toString(),bnb.address);   // known before it can be opened
            QCOMPARE(ring.holds({a}).size(),1);
            QVERIFY(ring.swapKeys(a,seed,tradeKey).isEmpty());   // not opened yet
            ring.setSealSeed(seed);
            QCOMPARE(ring.swapKeys(a,seed,tradeKey).value("evmKeyHex").toString(),QString(64,'a'));
            // moved to another folder, a sealed copy does not open
            QVERIFY(QFile::remove(b+"/"+DexWalletKeyRing::SealedName));
            QVERIFY(QFile::copy(a+"/"+DexWalletKeyRing::SealedName,b+"/"+DexWalletKeyRing::SealedName));
            DexWalletKeyRing fresh;fresh.setSealSeed(seed);
            QVERIFY(fresh.swapKeys(b,seed,tradeKey).isEmpty());
            // ended: the key and the sealed copy go
            ring.forget(a);
            QVERIFY(!QFile::exists(a+"/"+DexWalletKeyRing::SealedName));QVERIFY(!ring.isWalletFolder(a));
        }
    }
    // A market's order from the user's wallet: the wallet's key goes to that order's folder only;
    // every run of that folder carries it (never the trade account's), other folders keep the trade
    // account's keys, and a post that made nothing drops the key again
    void walletKeysRunOnlyTheirFolder() {
        QTemporaryDir root;QVERIFY(root.isValid());
        const auto dir=root.path(),trades=dir+"/evm-trades/97";
        auto put=[](const QString &path,const QByteArray &data){QFile f(path);return f.open(QIODevice::WriteOnly|QIODevice::Truncate) && f.setPermissions(QFileDevice::ReadOwner|QFileDevice::WriteOwner|QFileDevice::ExeOwner) && f.write(data)==data.size();};
        const auto ok=[](QJsonObject o){o.insert("schema","monzero-xmz-evm-helper-response-v1");o.insert("ok",true);return QJsonDocument(o).toJson(QJsonDocument::Compact);};
        const QJsonObject listing{{"id","0x"+QString(64,'a')},{"pair","BNB/XMZ"},{"side","sell-xmz"},{"value","0x6f05b59d3b20000"},{"xmz","150000000000000"},
            {"maker","0x55511132782276b5D14cFa7D6E0C5FA317eFe294"},{"expiresAt",4000000000.0},{"chainId",97.0}};
        QVERIFY(put(dir+"/listing.json",QJsonDocument(QJsonObject{{"listing",QJsonObject{{"listing",listing},{"signature","0x00"}}},{"takenBy",QJsonValue()}}).toJson()));
        QVERIFY(put(dir+"/resp-post.json",ok({{"posted",1}})));
        QVERIFY(put(dir+"/resp-serve.json",ok({{"taken",false}})));
        QVERIFY(put(dir+"/fail-post.json",QByteArray("{\"schema\":\"monzero-xmz-evm-helper-response-v1\",\"ok\":false,\"error\":\"not enough BNB\"}")));
        // The stand-in helper: logs, makes the offer's folder on a post (unless told to fail)
        const auto helper=dir+"/helper";
        QVERIFY(put(helper,QStringLiteral("#!/bin/sh\nreq=$(cat)\nprintf '%s\\n' \"$req\" >> %1/log\n"
            "cmd=$(printf %s \"$req\" | sed -n 's/.*\"command\":\"\\([A-Za-z]*\\)\".*/\\1/p')\n"
            "folder=$(printf %s \"$req\" | sed -n 's/.*\"tradeDir\":\"\\([^\"]*\\)\".*/\\1/p')\n"
            "if [ \"$cmd\" = post ] && [ -e %1/fail ]; then cat %1/fail-post.json; exit 0; fi\n"
            "if [ \"$cmd\" = post ]; then mkdir -p \"$folder\"; cp %1/listing.json \"$folder/listing.json\"; fi\n"
            "cat %1/resp-$cmd.json\n").arg(dir).toUtf8()));
        QFile self(helper);QVERIFY(self.open(QIODevice::ReadOnly));
        const auto digest=QString::fromLatin1(QCryptographicHash::hash(self.readAll(),QCryptographicHash::Sha256).toHex());
        const QJsonObject wallet{{"url","http://127.0.0.1:1"}};
        const QJsonObject config{{"schema","monzero-private-xmz-evm-market-v1"},{"helper",helper},{"helperDigest",digest},{"tradesDir",trades},
            {"evmRpc","http://127.0.0.1:18546"},{"chainId",97.0},{"accountIndex",0.0},{"mainWallet",wallet},{"swapWallet",wallet},{"relays",QJsonArray{"http://127.0.0.1:2"}}};
        const auto path=dir+"/market.json";
        QVERIFY(put(path,QJsonDocument(config).toJson(QJsonDocument::Compact)));QVERIFY(QFile::setPermissions(path,QFileDevice::ReadOwner|QFileDevice::WriteOwner));
        DexWalletKeyRing ring;ring.setSealSeed(QByteArray(64,'3'));
        EvmMarketJob job;QVERIFY(job.configure(path));
        job.setSwapKeys(QByteArray(64,'3'),QByteArray(64,'4'));job.setKeyRing(&ring);
        auto idle=[&]{for (int i=0;i<200 && job.status().value("busy").toBool();++i) QTest::qWait(25);};
        auto requests=[&]{QFile log(dir+"/log");QList<QJsonObject> out;if (log.open(QIODevice::ReadOnly)) for (const auto &l:log.readAll().split('\n')) if (!l.isEmpty()) out.append(QJsonDocument::fromJson(l).object());return out;};
        const DexWalletKeys mine{"BNB","bnb wallet","0x55511132782276b5D14cFa7D6E0C5FA317eFe294",QByteArray(64,'a')};
        // A post that fails: nothing was made, the key does not stay
        QVERIFY(put(dir+"/fail","1"));
        job.armWalletKeys(mine);
        QByteArray seed;
        QVERIFY(job.post(seed,97,"sell-xmz","500000000000000000","150000000000000",QString(),3600));idle();
        auto r=requests();QCOMPARE(r.size(),1);
        const auto failedFolder=r.last().value("tradeDir").toString();
        QCOMPARE(r.last().value("tick").toObject().value("swapKeys").toObject().value("evmKeyHex").toString(),QString(64,'a'));
        QVERIFY(!QFile::exists(failedFolder+"/"+DexWalletKeyRing::SealedName));QVERIFY(!QFileInfo::exists(failedFolder));
        QVERIFY(ring.folders().isEmpty());
        // A post that works: the folder trades from the wallet from now on
        QVERIFY(QFile::remove(dir+"/fail"));
        job.armWalletKeys(mine);
        QVERIFY(job.post(seed,97,"sell-xmz","500000000000000000","150000000000000",QString(),3600));idle();
        r=requests();QCOMPARE(r.size(),2);
        const auto folder=r.last().value("tradeDir").toString();
        const auto keys=r.last().value("tick").toObject().value("swapKeys").toObject();
        QCOMPARE(keys.value("walletKeys").toBool(),true);QCOMPARE(keys.value("evmKeyHex").toString(),QString(64,'a'));
        QCOMPARE(keys.value("swapSeedHex").toString(),QString(64,'3'));
        QVERIFY(QFile::exists(folder+"/"+DexWalletKeyRing::SealedName));
        QCOMPARE(QFileInfo(folder).permissions()&(QFileDevice::ReadGroup|QFileDevice::ReadOther|QFileDevice::ExeOther),QFileDevice::Permissions());
        // The arming was for that post only: the next post is the trade account's
        QVERIFY(job.post(seed,97,"sell-xmz","500000000000000000","150000000000000",QString(),3600));idle();
        r=requests();
        QVERIFY(!r.last().value("tick").toObject().value("swapKeys").toObject().contains("walletKeys"));
        QCOMPARE(r.last().value("tick").toObject().value("swapKeys").toObject().value("evmKeyHex").toString(),QString(64,'4'));
        // Serving the wallet's offer: the wallet's keys; My orders names the wallet
        bool sawWallet=false,sawAccount=false;
        for (int i=0;i<4;++i) {QByteArray s;job.step(s);idle();
            const auto q=requests().last();
            if (q.value("command")!="serve") continue;
            const auto k=q.value("tick").toObject().value("swapKeys").toObject();
            if (q.value("tradeDir")==folder) {sawWallet=true;QCOMPARE(k.value("evmKeyHex").toString(),QString(64,'a'));QVERIFY(k.value("walletKeys").toBool());}
            else {sawAccount=true;QCOMPARE(k.value("evmKeyHex").toString(),QString(64,'4'));}
        }
        QVERIFY(sawWallet);QVERIFY(sawAccount);
        for (const auto &v:job.status().value("mine").toList()) {
            const auto m=v.toMap();
            QCOMPARE(m.value("fromWallet").toBool(),m.value("folder")==folder);
            if (m.value("folder")==folder) QCOMPARE(m.value("wallet").toMap().value("wallet").toString(),QString("bnb wallet"));
        }
        // The wallet's key cannot be opened (another session's trading keys): its folder does not
        // run at all, never with the trade account's keys
        DexWalletKeyRing locked;locked.setSealSeed(QByteArray(64,'9'));
        job.setKeyRing(&locked);
        const int before=requests().size();
        for (int i=0;i<4;++i) {QByteArray s;job.step(s);idle();}
        for (const auto &q:requests().mid(before)) QVERIFY(q.value("tradeDir")!=folder);
    }
    // The engine's orders from the user's wallet: asked in Monzero Wallet first (the asker), placed
    // only with the key of the wallet chosen under "Trade from"; refused clearly without one
    void walletOrdersAskTheAppFirst() {
        QTemporaryDir root;QVERIFY(root.isValid());
        const auto dir=root.path(),trades=dir+"/evm-trades/97";
        auto put=[](const QString &path,const QByteArray &data){QFile f(path);return f.open(QIODevice::WriteOnly|QIODevice::Truncate) && f.setPermissions(QFileDevice::ReadOwner|QFileDevice::WriteOwner|QFileDevice::ExeOwner) && f.write(data)==data.size();};
        const auto ok=[](QJsonObject o){o.insert("schema","monzero-xmz-evm-helper-response-v1");o.insert("ok",true);return QJsonDocument(o).toJson(QJsonDocument::Compact);};
        // 0.5 tBNB for 1,500 XMZ
        const QJsonObject listing{{"id","0x"+QString(64,'a')},{"pair","BNB/XMZ"},{"side","sell-xmz"},{"value","0x6f05b59d3b20000"},{"xmz","150000000000000"},
            {"maker","0x5138775820628775ce6d90b7fee72c854d18cbf6"},{"expiresAt",4000000000.0},{"chainId",97.0}};
        QVERIFY(put(dir+"/resp-listings.json",ok({{"listings",QJsonArray{QJsonObject{{"signed",QJsonObject{{"listing",listing},{"signature","0x00"}}},{"relays",QJsonArray{"r1"}}}}}})));
        const auto helper=dir+"/helper";
        QVERIFY(put(helper,QStringLiteral("#!/bin/sh\nreq=$(cat)\nprintf '%s\\n' \"$req\" >> %1/log\n"
            "cmd=$(printf %s \"$req\" | sed -n 's/.*\"command\":\"\\([A-Za-z]*\\)\".*/\\1/p')\n"
            "cat %1/resp-$cmd.json 2>/dev/null || echo '{\"schema\":\"monzero-xmz-evm-helper-response-v1\",\"ok\":false,\"error\":\"no\"}'\n").arg(dir).toUtf8()));
        QFile self(helper);QVERIFY(self.open(QIODevice::ReadOnly));
        const auto digest=QString::fromLatin1(QCryptographicHash::hash(self.readAll(),QCryptographicHash::Sha256).toHex());
        const QJsonObject wallet{{"url","http://127.0.0.1:1"}};
        const QJsonObject config{{"schema","monzero-private-xmz-evm-market-v1"},{"helper",helper},{"helperDigest",digest},{"tradesDir",trades},
            {"evmRpc","http://127.0.0.1:18546"},{"chainId",97.0},{"accountIndex",0.0},{"mainWallet",wallet},{"swapWallet",wallet},{"relays",QJsonArray{"http://127.0.0.1:2"}}};
        const auto path=dir+"/market.json";
        QVERIFY(put(path,QJsonDocument(config).toJson(QJsonDocument::Compact)));QVERIFY(QFile::setPermissions(path,QFileDevice::ReadOwner|QFileDevice::WriteOwner));
        DexEngine engine;
        QVERIFY(engine.addEvmMarket(path));
        QVERIFY(engine.refreshEvmOffers("BNB/XMZ"));
        for (int i=0;i<200 && engine.evmMarketStatus().value("BNB").toMap().value("busy").toBool();++i) QTest::qWait(25);
        QCOMPARE(engine.evmMarketStatus().value("BNB").toMap().value("listings").toList().size(),1);
        engine.applyUnlockedTradeKeys(QByteArray(64,'3'),QByteArray(64,'4'),"0x5138775820628775ce6d90b7fee72c854d18cbf6");
        QStringList asked;
        engine.setTradeKeyAsker([&](const QString &n,const QString &w,const QString &o){asked<<n+"|"+w+"|"+o;return true;});
        QVariantList holds;bool holdsSent=false;
        engine.setTradeHoldsSink([&](const QVariantList &h){holds=h;holdsSent=true;});
        const QVariantList take{QVariantMap{{"id","0x"+QString(64,'a')},{"xmz",""}}};
        QCOMPARE(engine.walletNetworkFor(97),QString("BNB"));QCOMPARE(engine.walletNetworkFor(100000097),QString("BNB"));
        QCOMPARE(engine.walletNetworkFor(501000101),QString("SOL"));QCOMPARE(engine.walletNetworkFor(11155111),QString("ETH"));
        engine.setTradeFromWallets(true);
        // No BNB wallet chosen: refused, and the message says what to do
        QVERIFY(!engine.takeEvmOffers(take));QVERIFY(asked.isEmpty());
        QVERIFY(engine.evmMarketStatus().value("BNB").toMap().value("message").toString().contains("Create or restore a BNB Smart Chain wallet"));
        const QString addr="0x55511132782276b5D14cFa7D6E0C5FA317eFe294";
        engine.setTradeWallet("BNB","bnb wallet",addr);
        QVERIFY(engine.takeEvmOffers(take));
        QCOMPARE(asked.size(),1);
        QVERIFY(asked.first().startsWith("BNB|bnb wallet|Buy 1500 XMZ for 0.5 BNB"));
        QCOMPARE(engine.walletOrder().value("state").toString(),QString("asking"));
        QCOMPARE(engine.pendingTakes(),0);                     // nothing taken before the user confirms
        QVERIFY(!engine.takeEvmOffers(take));                  // one order waits at a time
        // Cancelled in the app: nothing placed
        QByteArray none;
        engine.tradeKeyAnswered("declined","You cancelled the order in Monzero Wallet.","BNB",QString(),none);
        QCOMPARE(engine.walletOrder().value("state").toString(),QString("declined"));
        QCOMPARE(engine.pendingTakes(),0);
        // The key of another wallet than the chosen one: refused, wiped
        QVERIFY(engine.takeEvmOffers(take));
        QByteArray other(64,'c');
        engine.tradeKeyAnswered("granted",QString(),"BNB","0x1111111111111111111111111111111111111111",other);
        QVERIFY(other.isEmpty());
        QCOMPARE(engine.walletOrder().value("state").toString(),QString("failed"));
        QCOMPARE(engine.pendingTakes(),0);
        // Confirmed with the chosen wallet's key: placed (the take runs from that wallet)
        QVERIFY(engine.takeEvmOffers(take));
        QByteArray key(64,'a');
        engine.tradeKeyAnswered("granted",QString(),"BNB",addr.toLower(),key);
        QVERIFY(key.isEmpty());
        QCOMPARE(engine.walletOrder().value("state").toString(),QString("placed"));
        // Holds: a wallet trade that is agreed holds its wallet; once finished its key goes
        auto *ring=engine.walletKeyRing();
        const auto agreed=trades+"/take-agreed";QVERIFY(QDir().mkpath(agreed));QVERIFY(put(agreed+"/journal.json","{}"));
        QVERIFY(ring->put(agreed,DexWalletKeys{"BNB","bnb wallet",addr,QByteArray(64,'a')}));
        engine.refreshWalletHolds();QVERIFY(holdsSent);
        QCOMPARE(holds.size(),1);QCOMPARE(holds.first().toMap().value("address").toString(),addr);
        QVERIFY(put(agreed+"/finished","finished\n"));
        engine.refreshWalletHolds();
        QVERIFY(holds.isEmpty());QVERIFY(!QFile::exists(agreed+"/"+DexWalletKeyRing::SealedName));
        // Off again: no asking
        engine.setTradeFromWallets(false);
        asked.clear();engine.takeEvmOffers(take);QVERIFY(asked.isEmpty());
    }
    // Direct (coin <-> coin) trades through a stand-in helper: the offers shown in book terms, a
    // take that agrees, the taker's approval of exactly the terms shown, steps until it swapped,
    // then the payout on the chain the coin came in on; our own offer posted and withdrawn.
    void directMarketRunsOffersTakesTradesAndPayouts() {
        QTemporaryDir root;QVERIFY(root.isValid());
        const auto dir=root.path(),trades=dir+"/direct";
        auto put=[](const QString &path,const QByteArray &data){QFile f(path);return f.open(QIODevice::WriteOnly|QIODevice::Truncate) && f.write(data)==data.size();};
        const QString maker="0x5138775820628775ce6d90b7fee72c854d18cbf6",contract="0x1111111111111111111111111111111111111111",zero="0x0000000000000000000000000000000000000000";
        auto coin=[&](double chain,const QString &hex,const QString &asset=QString()){return QJsonObject{{"chainId",chain},{"contract",contract},{"asset",asset.isEmpty() ? zero : asset},{"value",hex}};};
        // 0.5 BNB (testnet 97) offered for 0.01 ETH (Sepolia)
        const QJsonObject listing{{"schema","monzero-dex-direct-listing/1"},{"id","0x"+QString(64,'a')},{"pair","BNB/ETH"},{"maker",maker},
            {"mailbox","0x"+QString(64,'b')},{"gives",coin(97,"0x6f05b59d3b20000")},{"wants",coin(11155111,"0x2386f26fc10000")},
            {"createdAt",1800000000.0},{"expiresAt",4000000000.0}};
        const QJsonObject signedListing{{"listing",listing},{"signature","0x00"}};
        // 25 USDT (BNB Chain's, here its test network's) offered for 0.01 ETH
        auto usdtListing=listing;usdtListing.insert("id","0x"+QString(64,'9'));usdtListing.insert("pair","ETH/USDT-BSC");
        usdtListing.insert("gives",coin(97,"0x15af1d78b58c40000","0x55d398326f99059fF775485246999027B3197955"));
        const auto ok=[](QJsonObject o){o.insert("schema","monzero-xmz-evm-helper-response-v1");o.insert("ok",true);return QJsonDocument(o).toJson(QJsonDocument::Compact);};
        const QVariantMap give{{"chainId",11155111.0},{"coin","ETH"},{"value","10000000000000000"}},get{{"chainId",97.0},{"coin","BNB"},{"value","500000000000000000"}};
        const auto trade=[&](const QString &stage,bool done){return QJsonObject{{"direct",true},{"role","taker"},{"pair","BNB/ETH"},{"stage",stage},{"done",done},
            {"commitment","0x"+QString(64,'c')},{"tradeId","0x"+QString(64,'d')},{"gives",QJsonObject::fromVariantMap(give)},{"gets",QJsonObject::fromVariantMap(get)}};};
        auto agreedAnswer=trade("Leader(Start)",false);agreedAnswer.insert("agreed",true);
        QVERIFY(put(dir+"/resp-directListings.json",ok({{"listings",QJsonArray{QJsonObject{{"signed",signedListing},{"relays",QJsonArray{"r1","r2"}}},
            QJsonObject{{"signed",QJsonObject{{"listing",usdtListing},{"signature","0x00"}}},{"relays",QJsonArray{"r1"}}}}},{"relayErrors",QJsonArray{}}})));
        QVERIFY(put(dir+"/resp-directTake.json",ok(agreedAnswer)));
        QVERIFY(put(dir+"/resp-directApprove.json",ok(trade("Leader(Start)",false))));
        QVERIFY(put(dir+"/resp-directTick.json",ok(trade("Done(Swapped)",true))));
        QVERIFY(put(dir+"/resp-directPayout.json",ok({{"payout",QJsonObject{{"to",maker},{"tx","0x"+QString(64,'e')},{"amount","500000000000000000"}}}})));
        QVERIFY(put(dir+"/resp-directPost.json",ok({{"posted",1}})));
        QVERIFY(put(dir+"/resp-directCancel.json",ok({{"cancelled",true}})));
        QVERIFY(put(dir+"/resp-directServe.json",ok({{"taken",false},{"expired",false}})));
        QVERIFY(put(dir+"/take.json",QJsonDocument(QJsonObject{{"listing",signedListing}}).toJson()));
        auto ours=listing;ours.insert("id","0x"+QString(64,'f'));
        QVERIFY(put(dir+"/offer.json",QJsonDocument(QJsonObject{{"listing",QJsonObject{{"listing",ours},{"signature","0x00"}}},{"closed",false},{"answered",QJsonArray{}}}).toJson()));
        // The stand-in helper: logs each request, makes the folder a post or take makes, answers
        const auto helper=dir+"/helper";
        QVERIFY(put(helper,QStringLiteral("#!/bin/sh\nreq=$(cat)\nprintf '%s\\n' \"$req\" >> %1/log\n"
            "cmd=$(printf %s \"$req\" | sed -n 's/.*\"command\":\"\\([A-Za-z]*\\)\".*/\\1/p')\n"
            "folder=$(printf %s \"$req\" | sed -n 's/.*\"tradeDir\":\"\\([^\"]*\\)\".*/\\1/p')\n"
            "case $cmd in directTake) mkdir -p \"$folder\"; cp %1/take.json \"$folder/direct-take.json\"; echo '{}' > \"$folder/direct-journal.json\";;\n"
            " directPost) mkdir -p \"$folder\"; cp %1/offer.json \"$folder/direct-listing.json\";; esac\n"
            "cat %1/resp-$cmd.json\n").arg(dir).toUtf8()));
        QVERIFY(QFile::setPermissions(helper,QFileDevice::ReadOwner|QFileDevice::WriteOwner|QFileDevice::ExeOwner));
        QFile self(helper);QVERIFY(self.open(QIODevice::ReadOnly));
        const auto digest=QString::fromLatin1(QCryptographicHash::hash(self.readAll(),QCryptographicHash::Sha256).toHex());
        QJsonObject config{{"helper",helper},{"helperDigest",digest},{"tradesDir",trades},
            {"rpcs",QJsonObject{{"11155111","http://127.0.0.1:18545"},{"97","http://127.0.0.1:18546"}}},{"relays",QJsonArray{"http://127.0.0.1:2"}},{"mainnet",false},
            {"tokens",QJsonArray{100000097}}};
        {   // Malformed configs are refused
            auto one=config;one.insert("rpcs",QJsonObject{{"97","http://127.0.0.1:1"}});
            DirectMarketJob a;QVERIFY(!a.configure(one));
            auto token=config;token.insert("rpcs",QJsonObject{{"97","http://127.0.0.1:1"},{"501000201","http://127.0.0.1:1"}});
            DirectMarketJob b;QVERIFY(!b.configure(token));
            auto digestBad=config;digestBad.insert("helperDigest",QString(64,'0'));
            DirectMarketJob c;QVERIFY(!c.configure(digestBad));
        }
        DirectMarketJob job;QVERIFY(job.configure(config));
        auto idle=[&]{for (int i=0;i<200 && (job.status().value("busy").toBool() || job.status().value("queued").toInt()>0);++i) QTest::qWait(25);QTest::qWait(30);};
        auto mine=[&](const QString &kind){for (const auto &v:job.status().value("mine").toList()) if (v.toMap().value("kind")==kind) return v.toMap();return QVariantMap();};
        QCOMPARE(job.status().value("pairs").toStringList(),(QStringList{"BNB/ETH","BNB/USDT-BSC","ETH/USDT-BSC"}));
        {   // A token market must sit on a chain with a node
            auto lone=config;lone.insert("tokens",QJsonArray{501000202});
            DirectMarketJob d;QVERIFY(!d.configure(lone));
        }
        QVERIFY(job.refreshListings());idle();
        const auto shown=job.status().value("listings").toList();
        QCOMPARE(shown.size(),2);
        const auto l=shown.first().toMap();
        // The USDT offer: its own coin (market id), 18 decimals on BNB Chain, priced in USDT per ETH
        const auto u=shown.last().toMap();
        QCOMPARE(u.value("pair").toString(),QString("ETH/USDT-BSC"));
        QCOMPARE(u.value("gives").toMap().value("coin").toString(),QString("USDT-BSC"));
        QCOMPARE(u.value("gives").toMap().value("chainId").toDouble(),100000097.0);
        QCOMPARE(u.value("gives").toMap().value("amount").toString(),QString("25"));
        QCOMPARE(u.value("side").toString(),QString("buy"));    // it wants the base (ETH)
        QCOMPARE(u.value("price").toString(),QString("2500"));
        QCOMPARE(l.value("side").toString(),QString("sell"));    // it gives the pair's base (BNB)
        QCOMPARE(l.value("base").toString(),QString("0.5"));
        QCOMPARE(l.value("quote").toString(),QString("0.01"));
        QCOMPARE(l.value("price").toString(),QString("0.02"));
        QCOMPARE(l.value("relays").toInt(),2);
        // Nothing that spends runs without the trade keys
        QVERIFY(!job.take(l.value("id").toString()));QVERIFY(!job.step());
        job.setSwapKeys(QByteArray(64,'1'),QByteArray(64,'2'));
        QVERIFY(job.take(l.value("id").toString()));idle();
        QVERIFY(!job.take(l.value("id").toString()));   // once
        auto t=mine("take");
        QCOMPARE(t.value("state").toString(),QString("agreed"));
        QCOMPARE(t.value("gives").toMap().value("coin").toString(),QString("ETH"));   // we give what the maker wants
        QCOMPARE(t.value("trade").toMap().value("commitment").toString(),"0x"+QString(64,'c'));
        // Only the terms shown are approved
        QVERIFY(!job.approve(t.value("folder").toString(),"0x"+QString(64,'9')));
        QVERIFY(job.approve(t.value("folder").toString(),"0x"+QString(64,'c')));idle();
        QVERIFY(job.payout(t.value("folder").toString(),maker)==false);   // not finished yet
        QVERIFY(job.step());idle();
        t=mine("take");
        QCOMPARE(t.value("state").toString(),QString("done"));
        QVERIFY(!job.step());   // a finished trade needs no more steps
        // The BNB came in on chain 97: an EVM address there, not a Solana one
        QVERIFY(!job.payout(t.value("folder").toString(),"7xKXtg2CW87d97TXJSDpbD5jBkheTqA83TZRuJosgAsU"));
        QVERIFY(job.payout(t.value("folder").toString(),maker));idle();
        QCOMPARE(job.status().value("payout").toMap().value("amount").toString(),QString("500000000000000000"));
        // Our own offer: posted, served, withdrawn
        QVERIFY(!job.post(97,"1000",97,"2000",3600));   // one coin for itself
        QVERIFY(!job.post(97,"1000",501000102,"2000",3600));   // no node for that chain here
        QVERIFY(job.post(97,"1000",11155111,"2000",3600));idle();
        auto o=mine("offer");
        QCOMPARE(o.value("state").toString(),QString("open"));
        QVERIFY(job.step());idle();
        QCOMPARE(mine("offer").value("state").toString(),QString("open"));
        QVERIFY(job.cancel(o.value("folder").toString()));idle();
        QCOMPARE(mine("offer").value("state").toString(),QString("cancelled"));
        // USDT (BNB Chain's) for BNB: two coins of one chain
        QVERIFY(job.post(100000097,"1000",97,"2000",3600));idle();
        // What went to the helper: both nodes, the keys, and never the real-coin switch
        QFile log(dir+"/log");QVERIFY(log.open(QIODevice::ReadOnly));
        const auto lines=log.readAll().split('\n');
        QStringList commands;bool sawToken=false;
        for (const auto &line:lines) {
            if (line.isEmpty()) continue;
            const auto r=QJsonDocument::fromJson(line).object();
            commands<<r.value("command").toString();
            QVERIFY(!r.contains("directMainnet"));
            QCOMPARE(r.value("direct").toObject().value("rpcs").toObject().size(),2);
            if (r.value("command")=="directApprove") QCOMPARE(r.value("commitment").toString(),"0x"+QString(64,'c'));
            if (r.value("command")=="directPayout") {QCOMPARE(r.value("chainId").toDouble(),97.0);QCOMPARE(r.value("payoutAddress").toString(),maker);}
            if (r.value("command")=="directPost") QCOMPARE(r.value("directOffer").toObject().value("lifetimeSecs").toDouble(),3600.0);
            // A USDT coin goes to the helper as its chain plus the token
            if (r.value("command")=="directPost" && r.value("directOffer").toObject().contains("givesToken")) {
                QCOMPARE(r.value("directOffer").toObject().value("givesChainId").toDouble(),97.0);
                QCOMPARE(r.value("directOffer").toObject().value("givesToken").toString(),QString("usdt"));
                sawToken=true;
            }
            if (r.value("command")!="directListings") QVERIFY(r.value("direct").toObject().contains("swapKeys"));
        }
        QVERIFY2(commands.join(',').startsWith("directListings,directTake,directApprove,directTick,directPayout,directPost"),qPrintable(commands.join(',')));
        QVERIFY(commands.contains("directServe"));QVERIFY(commands.contains("directCancel"));
        QVERIFY(sawToken);
        // After a restart: the finished trade and the withdrawn offer are found again
        DirectMarketJob again;QVERIFY(again.configure(config));
        QStringList states;for (const auto &v:again.status().value("mine").toList()) states<<v.toMap().value("kind").toString()+":"+v.toMap().value("state").toString();
        states.sort();
        QCOMPARE(states,(QStringList{"offer:cancelled","offer:open","take:agreed"}));   // its next step reads it as finished
    }
    // The web page's direct (coin <-> coin) asks through the loopback bridge: refused before the
    // page is connected; once connected, list/post/take/cancel reach the engine as asked, approval
    // is not something the page can ask for, and a finished trade is paid to the accepted account
    void webBridgeDirectRoutes() {
        QTemporaryDir root;QVERIFY(root.isValid());
        FakeBridgeEngine engine;
        DexWebBridge bridge(&engine,{"https://monzero.org"},false);
        QVERIFY(bridge.listen(root.filePath("bridge.ini")));
        const int port=bridge.port();
        QVERIFY(port>=DexWebBridge::FirstPort);
        auto http=[&](const QByteArray &method,const QByteArray &path,const QJsonObject &body,const QByteArray &token){
            QTcpSocket socket;socket.connectToHost(QHostAddress::LocalHost,quint16(port));
            if (!socket.waitForConnected(3000)) return QPair<int,QJsonObject>{0,{}};
            const auto data=body.isEmpty() ? QByteArray() : QJsonDocument(body).toJson(QJsonDocument::Compact);
            QByteArray req=method+" "+path+" HTTP/1.1\r\nHost: 127.0.0.1:"+QByteArray::number(port)+"\r\nOrigin: https://monzero.org\r\n";
            if (!token.isEmpty()) req+="Authorization: Bearer "+token+"\r\n";
            req+="Content-Type: application/json\r\nContent-Length: "+QByteArray::number(data.size())+"\r\n\r\n"+data;
            socket.write(req);
            QByteArray reply;
            for (int i=0;i<100 && socket.state()!=QAbstractSocket::UnconnectedState;++i) {QTest::qWait(20);reply+=socket.readAll();}
            reply+=socket.readAll();
            const int status=reply.mid(9,3).toInt();
            return QPair<int,QJsonObject>{status,QJsonDocument::fromJson(reply.mid(reply.indexOf("\r\n\r\n")+4)).object()};
        };
        QCOMPARE(http("POST","/v1/direct/take",{{"id","0x"+QString(64,'a')}},{}).first,401);
        QVERIFY(engine.calls.isEmpty());
        // Connect: MetaMask and a Solana wallet, accepted in the wallet
        const auto pair=http("POST","/v1/pair",{{"account","0xaD13C3F11Dd4FeE608e6764ac3e48b03952E630b"},{"solAccount","7xKXtg2CW87d97TXJSDpbD5jBkheTqA83TZRuJosgAsU"}},{});
        QCOMPARE(pair.first,200);
        QVERIFY(bridge.acceptPairing(pair.second.value("id").toString()));
        const auto token=http("GET","/v1/pair?id="+pair.second.value("id").toString().toLatin1(),{},{}).second.value("token").toString().toLatin1();
        QVERIFY(!token.isEmpty());
        // The status carries the wallet's own view of the direct market
        const auto status=http("GET","/v1/status",{},token).second;
        QVERIFY(status.value("features").toArray().contains("direct"));
        QCOMPARE(status.value("direct").toObject().value("pairs").toArray().first().toString(),QString("BNB/ETH"));
        QCOMPARE(http("POST","/v1/direct/refresh",{},token).second.value("ok").toBool(),true);
        QCOMPARE(http("POST","/v1/direct/offer",{{"givesChainId",97},{"gives","0.5"},{"wantsChainId",11155111},{"wants","0.01"},{"hours",6}},token).second.value("ok").toBool(),true);
        QCOMPARE(http("POST","/v1/direct/take",{{"id","not-an-id"}},token).first,400);
        QCOMPARE(http("POST","/v1/direct/take",{{"id","0x"+QString(64,'a')}},token).second.value("ok").toBool(),true);
        QCOMPARE(http("POST","/v1/direct/cancel",{{"folder","/t/offer-1"}},token).second.value("ok").toBool(),true);
        // Approval is the wallet's alone; there is no such ask
        QCOMPARE(http("POST","/v1/direct/approve",{{"folder","/t/take-1"},{"commitment","0x"+QString(64,'c')}},token).first,404);
        QCOMPARE(engine.calls,(QStringList{"refresh","post 97 0.5 11155111 0.01 6","take 0x"+QString(64,'a'),"cancel /t/offer-1"}));
        // A finished swap pays what came in (SOL) to the Solana wallet accepted above; once
        engine.calls.clear();
        QSignalSpy attention(&bridge,&DexWebBridge::attention);
        auto finished=engine.directState;
        finished.insert("mine",QVariantList{
            QVariantMap{{"folder","/t/take-1"},{"kind","take"},{"state","agreed"},{"trade",QVariantMap{{"approved",false},{"commitment","0x"+QString(64,'c')}}}},
            QVariantMap{{"folder","/t/take-2"},{"kind","take"},{"state","done"},{"wants",QVariantMap{{"chainId",501000102.0},{"coin","SOL"}}},
                        {"gives",QVariantMap{{"chainId",11155111.0},{"coin","ETH"}}},{"trade",QVariantMap{{"stage","Done(Swapped)"},{"done",true}}}}});
        engine.setDirect(finished);
        engine.setDirect(finished);
        QCOMPARE(engine.calls,(QStringList{"payout /t/take-2 7xKXtg2CW87d97TXJSDpbD5jBkheTqA83TZRuJosgAsU"}));
        QCOMPARE(attention.count(),1);   // the take waiting for approval, announced once
    }
    // The Monero trading wallet: Monero's own wallet RPC (a stand-in named like it) started on a
    // remote Monero node for the network, its wallet opened through the helper, XMR in 12 places
    void xmrWalletServiceRunsMoneroWalletRpcOnARemoteNode() {
        QTemporaryDir root;QVERIFY(root.isValid());
        const auto dir=root.path();
        auto put=[](const QString &path,const QByteArray &data){QFile f(path);return f.open(QIODevice::WriteOnly|QIODevice::Truncate) && f.write(data)==data.size()
            && f.setPermissions(QFileDevice::ReadOwner|QFileDevice::WriteOwner|QFileDevice::ExeOwner);};
        const auto rpc=dir+"/monero-wallet-rpc",helper=dir+"/helper";
        QVERIFY(put(rpc,QStringLiteral("#!/bin/sh\nprintf '%s\\n' \"$@\" > %1/args\nport=; prev=\nfor a in \"$@\"; do [ \"$prev\" = --rpc-bind-port ] && port=$a; prev=$a; done\n"
            "echo 'monero:secret' > \"monero-wallet-rpc.$port.login\"\nexec sleep 30\n").arg(dir).toUtf8()));
        QVERIFY(put(helper,QStringLiteral("#!/bin/sh\ncat > %1/helper-request\n"
            "echo '{\"schema\":\"monzero-xmz-evm-helper-response-v1\",\"ok\":true,\"address\":\"5AAAA\",\"balanceAtoms\":\"1500000000000\",\"unlockedAtoms\":\"1250000000000\",\"height\":1}'\n").arg(dir).toUtf8()));
        const auto digest=[](const QString &p){QFile f(p);f.open(QIODevice::ReadOnly);return QString::fromLatin1(QCryptographicHash::hash(f.readAll(),QCryptographicHash::Sha256).toHex());};
        DexEngine engine;
        QCOMPARE(engine.xmrWalletStatus().value("state").toString(),QString("unconfigured"));
        QVERIFY(!engine.configureXmrWallets(dir+"/xmr",rpc,digest(rpc),"no-port",QStringLiteral("--stagenet"),helper,digest(helper)));
        QVERIFY(engine.configureXmrWallets(dir+"/xmr",rpc,digest(rpc),"31.70.193.31:38089",QStringLiteral("--stagenet"),helper,digest(helper)));
        QTRY_COMPARE_WITH_TIMEOUT(engine.xmrWalletStatus().value("state").toString(),QString("ready"),15000);
        const auto s=engine.xmrWalletStatus();
        QCOMPARE(s.value("coin").toString(),QString("xmr"));
        QCOMPARE(s.value("balance").toString(),QString("1.5"));
        QCOMPARE(s.value("unlocked").toString(),QString("1.25"));
        QCOMPARE(s.value("daemon").toString(),QString("31.70.193.31:38089"));
        QFile args(dir+"/args");QVERIFY(args.open(QIODevice::ReadOnly));
        const auto list=QString::fromUtf8(args.readAll()).split('\n');
        QCOMPARE(list.value(0),QString("--stagenet"));
        QCOMPARE(list.value(list.indexOf("--daemon-address")+1),QString("31.70.193.31:38089"));
        QVERIFY(list.value(list.indexOf("--wallet-dir")+1).startsWith(dir+"/xmr/xmr-wallet/"));
        // The wallet was opened through the helper with the Monero wallet's own password file
        QFile request(dir+"/helper-request");QVERIFY(request.open(QIODevice::ReadOnly));
        const auto r=QJsonDocument::fromJson(request.readAll()).object().value("xmzWallet").toObject();
        QCOMPARE(r.value("action").toString(),QString("open"));
        QCOMPARE(r.value("passwordFile").toString(),dir+"/xmr/xmr-wallet.password");
        QVERIFY(r.value("wallet").toObject().value("loginFile").toString().contains("/monero-wallet-rpc."));
        // Amounts in XMR become 12-place atoms; a bad amount sends nothing
        QVERIFY(!engine.sendFromXmrWallet("5"+QString(94,'B'),"0.0000000000001"));
        QVERIFY(engine.sendFromXmrWallet("5"+QString(94,'B'),"0.5"));
        QTRY_VERIFY_WITH_TIMEOUT(QJsonDocument::fromJson([&]{QFile f(dir+"/helper-request");f.open(QIODevice::ReadOnly);return f.readAll();}()).object()
            .value("xmzWallet").toObject().value("atoms").toString()=="500000000000",10000);
    }
    // The wallet RPC's command line: on Windows the wallet folder and log go as paths relative to the
    // service folder the process runs in, so a user folder like "C:\\Users\\Zoë" never reaches its
    // ANSI argv; elsewhere absolute, as before
    void walletRpcArgumentsKeepNonAsciiFoldersOffTheCommandLine() {
        const QString dir=QString::fromUtf8("/home/Zo\xc3\xab T\xc3\xabst/dex/xmz-wallet");
        const auto relative=SwapWalletRpcProcess::launchArguments(dir,"127.0.0.1:6175",40000,QString(),true);
        QCOMPARE(relative.value(relative.indexOf("--wallet-dir")+1),QString("wallets"));
        QCOMPARE(relative.value(relative.indexOf("--log-file")+1),QString("rpc.log"));
        QCOMPARE(relative.value(relative.indexOf("--daemon-address")+1),QString("127.0.0.1:6175"));
        for (const auto &a:relative) for (const QChar c:a) QVERIFY2(c.unicode()<128,qPrintable(a));
        const auto absolute=SwapWalletRpcProcess::launchArguments(dir,"node.example:16175",40000,"--testnet",false);
        QCOMPARE(absolute.first(),QString("--testnet"));
        QCOMPARE(absolute.value(absolute.indexOf("--wallet-dir")+1),dir+"/wallets");
        QCOMPARE(absolute.value(absolute.indexOf("--log-file")+1),dir+"/rpc.log");
        QCOMPARE(absolute.value(absolute.indexOf("--rpc-bind-port")+1),QString("40000"));
    }
    // The XMZ trading wallets read the chain from the node the user chose in the GUI (it was always
    // 127.0.0.1:6175): asked before they start, they start there; asked later, they move there once
    // nothing depends on them, on the same folders and ports
    void xmzTradingWalletsUseTheUsersNode() {
        QTemporaryDir root;QVERIFY(root.isValid());
        const auto dir=root.path();
        auto put=[](const QString &path,const QByteArray &data){QFile f(path);return f.open(QIODevice::WriteOnly|QIODevice::Truncate) && f.write(data)==data.size()
            && f.setPermissions(QFileDevice::ReadOwner|QFileDevice::WriteOwner|QFileDevice::ExeOwner);};
        const auto rpc=dir+"/monzero-wallet-rpc",helper=dir+"/helper";
        QVERIFY(put(rpc,QStringLiteral("#!/bin/sh\necho \"$*\" >> %1/launches\nport=; prev=\nfor a in \"$@\"; do [ \"$prev\" = --rpc-bind-port ] && port=$a; prev=$a; done\n"
            "echo 'monzero:secret' > \"monzero-wallet-rpc.$port.login\"\nexec sleep 60\n").arg(dir).toUtf8()));
        QVERIFY(put(helper,QStringLiteral("#!/bin/sh\ncat > /dev/null\n"
            "echo '{\"schema\":\"monzero-xmz-evm-helper-response-v1\",\"ok\":true,\"address\":\"FAAAA\",\"balanceAtoms\":\"0\",\"unlockedAtoms\":\"0\",\"height\":1}'\n").toUtf8()));
        const auto digest=[](const QString &p){QFile f(p);f.open(QIODevice::ReadOnly);return QString::fromLatin1(QCryptographicHash::hash(f.readAll(),QCryptographicHash::Sha256).toHex());};
        const auto launches=[&]{QFile f(dir+"/launches");f.open(QIODevice::ReadOnly);return QString::fromUtf8(f.readAll()).split('\n',Qt::SkipEmptyParts);};
        DexEngine engine;
        for (const auto &bad:{"","node.example","node.example:0","node.example:70000","[::1]:6175","http://node.example:6175","-bad:6175"})
            QVERIFY2(!engine.setXmzNode(bad),bad);
        QVERIFY(engine.setXmzNode("node.example:16175"));
        QVERIFY(engine.configureDexWallets(dir+"/dex",rpc,digest(rpc),16175,QStringLiteral("--testnet"),helper,digest(helper)));
        engine.dexWallets()->setWaitForTradingKey(false);   // the trading-password flow (wallet made by the helper)
        QTRY_COMPARE_WITH_TIMEOUT(engine.dexWalletStatus().value("state").toString(),QString("ready"),15000);
        QTRY_COMPARE_WITH_TIMEOUT(launches().size(),3,15000);
        for (const auto &l:launches()) QVERIFY2(l.contains("--daemon-address node.example:16175"),qPrintable(l));
        QCOMPARE(engine.dexWalletStatus().value("node").toString(),QString("node.example:16175"));
        // The user switches to their local node: the wallets move to it ("localhost" is 127.0.0.1)
        QVERIFY(engine.setXmzNode("localhost:16175"));
        QTRY_COMPARE_WITH_TIMEOUT(launches().size(),6,60000);
        QTRY_COMPARE_WITH_TIMEOUT(engine.dexWalletStatus().value("state").toString(),QString("ready"),15000);
        for (const auto &l:launches().mid(3)) QVERIFY2(l.contains("--daemon-address 127.0.0.1:16175"),qPrintable(l));
        // Another port: the services keep their folders (bound to 16175) and connect to the new port
        QVERIFY(engine.setXmzNode("203.0.113.5:26175"));
        QTRY_COMPARE_WITH_TIMEOUT(launches().size(),9,60000);
        QTRY_COMPARE_WITH_TIMEOUT(engine.dexWalletStatus().value("state").toString(),QString("ready"),15000);
        for (const auto &l:launches().mid(6)) QVERIFY2(l.contains("--daemon-address 203.0.113.5:26175"),qPrintable(l));
        QCOMPARE(engine.dexWalletStatus().value("node").toString(),QString("203.0.113.5:26175"));
        // The same node again changes nothing
        QVERIFY(engine.setXmzNode("203.0.113.5:26175"));
        QTest::qWait(1500);QCOMPARE(launches().size(),9);
        engine.dexWallets()->stopNow();
    }
    // Trading keys from the user's own XMZ wallet: fixed vectors (computed independently with
    // Python's hmac/hashlib), the same keys every time, nothing from view-only or bad keys
    void tradingKeysDeriveFromTheWalletsSpendKey() {
        auto k=DexWalletDerivedKeys::derive("0f1e2d3c4b5a69788796a5b4c3d2e1f00112233445566778899aabbccddeeff0");
        QVERIFY(k.ok);
        QCOMPARE(k.swapSeedHex,QByteArray("a3acaef709581333e62fee6c6d389db82bf5c39ea024d65d1308dbe4e93570ad"));
        QCOMPARE(k.evmKeyHex,QByteArray("0028c037fa7ddb557f6090b0cdc0ec6d306d9156917472c723ae1ce9f2b68d85"));
        QCOMPARE(k.xmzTradingSpendKeyHex,QByteArray("c949bcfbac33bd2ed080a328333de9ee48c26351fc890a3dac1a3a302f3ad900"));
        auto upper=DexWalletDerivedKeys::derive("0F1E2D3C4B5A69788796A5B4C3D2E1F00112233445566778899AABBCCDDEEFF0");
        QCOMPARE(upper.evmKeyHex,k.evmKeyHex);
        auto one=DexWalletDerivedKeys::derive("01"+QString(62,QLatin1Char('0')));
        QVERIFY(one.ok);
        QCOMPARE(one.swapSeedHex,QByteArray("f2a06e0cc47f67fdd561fd583b1df856622a6de9df500ea32bc8c57e5914588e"));
        QCOMPARE(one.evmKeyHex,QByteArray("5c27df20e5e56910deb5fa3bb6bf54a4c6d7e0b656325e6b5667233e28534efc"));
        QCOMPARE(one.xmzTradingSpendKeyHex,QByteArray("72c7d345397060ef9ea762e55ffd97d994a8f3899e8146210b707336f1da6202"));
        // View-only / hardware wallets (no spend key), wrong lengths, not hex
        for (const auto &bad:{QString(),QString(64,QLatin1Char('0')),QString(63,QLatin1Char('a')),QString(66,QLatin1Char('a')),QString("zz")+QString(62,QLatin1Char('a'))})
            QVERIFY2(!DexWalletDerivedKeys::derive(bad).ok,qPrintable(bad));
        DexWalletDerivedKeys::wipe(k);
        QVERIFY(!k.ok);QVERIFY(k.swapSeedHex.isEmpty() && k.evmKeyHex.isEmpty() && k.xmzTradingSpendKeyHex.isEmpty());
    }
    // The open XMZ wallet unlocks trading by itself (no trading password): the first wallet becomes
    // home; another wallet, a view-only or hardware wallet does not unlock; a device with
    // trading-password keys keeps them
    void tradingKeysUnlockFromTheHomeWallet() {
        QTemporaryDir root;QVERIFY(root.isValid());
        const auto dir=root.path();
        auto put=[](const QString &path,const QByteArray &data){QFile f(path);return f.open(QIODevice::WriteOnly|QIODevice::Truncate) && f.write(data)==data.size()
            && f.setPermissions(QFileDevice::ReadOwner|QFileDevice::WriteOwner|QFileDevice::ExeOwner);};
        const auto rpc=dir+"/monzero-wallet-rpc",helper=dir+"/helper";
        QVERIFY(put(rpc,QByteArray("#!/bin/sh\nport=; prev=\nfor a in \"$@\"; do [ \"$prev\" = --rpc-bind-port ] && port=$a; prev=$a; done\n"
            "echo 'monzero:secret' > \"monzero-wallet-rpc.$port.login\"\nexec sleep 60\n")));
        QVERIFY(put(helper,QByteArray("#!/bin/sh\ncat > /dev/null\n"
            "echo '{\"schema\":\"monzero-xmz-evm-helper-response-v1\",\"ok\":true,\"address\":\"FTRADING\",\"balanceAtoms\":\"0\",\"unlockedAtoms\":\"0\",\"height\":1}'\n")));
        const auto digest=[](const QString &p){QFile f(p);f.open(QIODevice::ReadOnly);return QString::fromLatin1(QCryptographicHash::hash(f.readAll(),QCryptographicHash::Sha256).toHex());};
        const QString home=QStringLiteral("F")+QString(94,QLatin1Char('a')),other=QStringLiteral("F")+QString(94,QLatin1Char('b'));
        FakeXmzWallet w;w.primary=home;w.spendKey="0f1e2d3c4b5a69788796a5b4c3d2e1f00112233445566778899aabbccddeeff0";
        {
            DexEngine engine;
            QVERIFY(!engine.unlockDexKeysFromWallet(&w));   // trading wallets not configured yet
            QVERIFY(engine.configureDexWallets(dir+"/dex",rpc,digest(rpc),16175,QStringLiteral("--testnet"),helper,digest(helper)));
            QVERIFY(engine.dexWalletStatus().value("keysFromWallet").toBool());
            // Another wallet is not home once home is set; view-only and hardware never unlock
            FakeXmzWallet view;view.primary=w.primary;view.spendKey=w.spendKey;view.viewOnly=true;
            QVERIFY(!engine.unlockDexKeysFromWallet(&view));
            QVERIFY(engine.dexWalletStatus().value("keysMessage").toString().contains("view-only"));
            FakeXmzWallet hw;hw.primary=w.primary;hw.spendKey=w.spendKey;hw.hardware=true;
            QVERIFY(!engine.unlockDexKeysFromWallet(&hw));
            QVERIFY(engine.xmzHomeAddress().isEmpty());
            QVERIFY(engine.unlockDexKeysFromWallet(&w));
            QCOMPARE(engine.xmzHomeAddress(),home);
            QVERIFY(QFile::exists(dir+"/dex/trade-keys.from-wallet"));
            QFile marker(dir+"/dex/trade-keys.from-wallet");QVERIFY(marker.open(QIODevice::ReadOnly));
            const auto text=marker.readAll();
            QVERIFY(!text.contains("0f1e2d3c") && !text.contains("0028c037") && !text.contains("a3acaef7"));   // no secret on disk
            QVERIFY(!QFile::exists(dir+"/dex/trade-keys.json"));
            QVERIFY(engine.unlockDexKeysFromWallet(&w));   // already unlocked
            engine.dexWallets()->stopNow();
        }
        {
            // Next start: another wallet open does not unlock (and says which wallet is home)
            DexEngine engine;
            QVERIFY(engine.configureDexWallets(dir+"/dex",rpc,digest(rpc),16175,QStringLiteral("--testnet"),helper,digest(helper)));
            FakeXmzWallet second;second.primary=other;second.spendKey="01"+QString(62,QLatin1Char('0'));
            QVERIFY(!engine.unlockDexKeysFromWallet(&second));
            QVERIFY2(engine.dexWalletStatus().value("keysMessage").toString().contains("home wallet Faaaaaaa"),qPrintable(engine.dexWalletStatus().value("keysMessage").toString()));
            QCOMPARE(engine.xmzHomeAddress(),home);
            QVERIFY(engine.unlockDexKeysFromWallet(&w));
            engine.dexWallets()->stopNow();
        }
        {
            // A device on trading-password keys (Windows store) keeps them: no unlock from the wallet
            QTemporaryDir other;QVERIFY(other.isValid());
            QVERIFY(QDir().mkpath(other.path()+"/dex"));
            QVERIFY(put(other.path()+"/dex/trade-keys.json",QByteArray("{}")));
            DexEngine engine;
            QVERIFY(engine.configureDexWallets(other.path()+"/dex",rpc,digest(rpc),16175,QStringLiteral("--testnet"),helper,digest(helper)));
            if (engine.usingTradeKeyStore()) {
                QVERIFY(!engine.dexWalletStatus().value("keysFromWallet").toBool());
                QVERIFY(!engine.unlockDexKeysFromWallet(&w));
                QVERIFY(engine.xmzHomeAddress().isEmpty());
            }
            engine.dexWallets()->stopNow();
        }
    }
    // Trading keys from the user's wallet: the XMZ trading wallet is made from the derived key (so a
    // restore brings it back), never at random. The service waits without one; once the home wallet
    // unlocks, the maker gets the derived key, the wallet password and the home wallet's height.
    void tradingWalletIsMadeFromTheHomeWallet() {
        QTemporaryDir root;QVERIFY(root.isValid());
        const auto dir=root.path();
        auto put=[](const QString &path,const QByteArray &data){QFile f(path);return f.open(QIODevice::WriteOnly|QIODevice::Truncate) && f.write(data)==data.size()
            && f.setPermissions(QFileDevice::ReadOwner|QFileDevice::WriteOwner|QFileDevice::ExeOwner);};
        const auto rpc=dir+"/monzero-wallet-rpc",helper=dir+"/helper";
        QVERIFY(put(rpc,QByteArray("#!/bin/sh\nport=; prev=\nfor a in \"$@\"; do [ \"$prev\" = --rpc-bind-port ] && port=$a; prev=$a; done\n"
            "echo 'monzero:secret' > \"monzero-wallet-rpc.$port.login\"\nexec sleep 60\n")));
        // The helper logs each action; "open" would create a random wallet in the real one
        QVERIFY(put(helper,QStringLiteral("#!/bin/sh\nreq=$(cat)\ncase \"$req\" in *'\"action\":\"open\"'*) echo open >> %1/opens;; esac\n"
            "echo '{\"schema\":\"monzero-xmz-evm-helper-response-v1\",\"ok\":true,\"address\":\"FTRADING\",\"balanceAtoms\":\"0\",\"unlockedAtoms\":\"0\",\"height\":1}'\n").arg(dir).toUtf8()));
        const auto digest=[](const QString &p){QFile f(p);f.open(QIODevice::ReadOnly);return QString::fromLatin1(QCryptographicHash::hash(f.readAll(),QCryptographicHash::Sha256).toHex());};
        const auto opens=[&]{QFile f(dir+"/opens");return f.open(QIODevice::ReadOnly) ? f.readAll().count('\n') : 0;};
        QString madePath;QByteArray madePassword,madeKey;quint64 madeHeight=0;QString madeNet="unset";
        DexEngine engine;
        engine.dexWallets()->setWalletMaker([&](const QString &path,const QByteArray &password,const QByteArray &key,quint64 height,const QString &net){
            madePath=path;madePassword=password;madeKey=key;madeHeight=height;madeNet=net;
            QDir().mkpath(QFileInfo(path).absolutePath());
            QFile k(path+".keys");return k.open(QIODevice::WriteOnly) && k.write("keys")==4;
        });
        QVERIFY(engine.configureDexWallets(dir+"/dex",rpc,digest(rpc),16175,QStringLiteral("--testnet"),helper,digest(helper)));
        QTRY_COMPARE_WITH_TIMEOUT(engine.dexWalletStatus().value("state").toString(),QString("waiting"),15000);
        QTest::qWait(500);
        QCOMPARE(opens(),0);   // no random wallet
        QVERIFY(madePath.isEmpty());
        FakeXmzWallet w;w.primary=QStringLiteral("F")+QString(94,QLatin1Char('a'));w.spendKey="0f1e2d3c4b5a69788796a5b4c3d2e1f00112233445566778899aabbccddeeff0";
        w.setProperty("walletCreationHeight",QVariant::fromValue<quint64>(41234));
        QVERIFY(engine.unlockDexKeysFromWallet(&w));
        QTRY_COMPARE_WITH_TIMEOUT(engine.dexWalletStatus().value("state").toString(),QString("ready"),15000);
        QCOMPARE(madePath,dir+"/dex/xmz-wallet/wallets/dex");
        QCOMPARE(madeKey,QByteArray("c949bcfbac33bd2ed080a328333de9ee48c26351fc890a3dac1a3a302f3ad900"));
        QCOMPARE(madeHeight,quint64(41234));
        QCOMPARE(madeNet,QString("--testnet"));
        QFile pw(dir+"/dex/xmz-wallet.password");QVERIFY(pw.open(QIODevice::ReadOnly));
        QCOMPARE(madePassword,pw.readAll().trimmed());
        QCOMPARE(opens(),1);
        engine.dexWallets()->stopNow();
        // Next start: the wallet file exists, so it opens at once (no waiting, no second make)
        madePath.clear();
        DexEngine again;
        again.dexWallets()->setWalletMaker([&](const QString &path,const QByteArray &,const QByteArray &,quint64,const QString &){madePath=path;return false;});
        QVERIFY(again.configureDexWallets(dir+"/dex",rpc,digest(rpc),16175,QStringLiteral("--testnet"),helper,digest(helper)));
        QTRY_COMPARE_WITH_TIMEOUT(again.dexWalletStatus().value("state").toString(),QString("ready"),15000);
        QVERIFY(madePath.isEmpty());
        again.dexWallets()->stopNow();
        // A device on trading-password keys keeps the old behaviour (its wallet is opened/created by the helper)
        QTemporaryDir legacy;QVERIFY(legacy.isValid());
        QVERIFY(QDir().mkpath(legacy.path()+"/dex"));
        QVERIFY(put(legacy.path()+"/dex/trade-keys.json",QByteArray("{}")));
        DexEngine old;
        QVERIFY(old.configureDexWallets(legacy.path()+"/dex",rpc,digest(rpc),16175,QStringLiteral("--testnet"),helper,digest(helper)));
        if (old.usingTradeKeyStore()) QTRY_COMPARE_WITH_TIMEOUT(old.dexWalletStatus().value("state").toString(),QString("ready"),15000);
        old.dexWallets()->stopNow();
    }
    // Moving trading XMZ back goes only to the home address the user confirmed (never "whichever
    // wallet is open"), and the outcome is the wallet's answer: the transaction ID, or the error
    void xmzReturnGoesHomeAndReportsTheRealOutcome() {
        QTemporaryDir root;QVERIFY(root.isValid());
        const auto dir=root.path();
        auto put=[](const QString &path,const QByteArray &data){QFile f(path);return f.open(QIODevice::WriteOnly|QIODevice::Truncate) && f.write(data)==data.size()
            && f.setPermissions(QFileDevice::ReadOwner|QFileDevice::WriteOwner|QFileDevice::ExeOwner);};
        const auto rpc=dir+"/monzero-wallet-rpc",helper=dir+"/helper";
        QVERIFY(put(rpc,QByteArray("#!/bin/sh\nport=; prev=\nfor a in \"$@\"; do [ \"$prev\" = --rpc-bind-port ] && port=$a; prev=$a; done\n"
            "echo 'monzero:secret' > \"monzero-wallet-rpc.$port.login\"\nexec sleep 60\n")));
        // send: fails while the file "refuse" exists, else answers with a transaction hash
        QVERIFY(put(helper,QStringLiteral("#!/bin/sh\nreq=$(cat)\nok='{\"schema\":\"monzero-xmz-evm-helper-response-v1\",\"ok\":true,\"address\":\"FTRADING\",\"balanceAtoms\":\"500\",\"unlockedAtoms\":\"500\",\"height\":1'\n"
            "case \"$req\" in *'\"action\":\"send\"'*) echo \"$req\" >> %1/sends\n"
            "  if [ -e %1/refuse ]; then echo '{\"schema\":\"monzero-xmz-evm-helper-response-v1\",\"ok\":false,\"error\":\"not enough unlocked money\"}'; exit 0; fi\n"
            "  echo \"$ok,\\\"sent\\\":{\\\"txHashes\\\":[\\\"ab12cd\\\"]}}\"; exit 0;; esac\necho \"$ok}\"\n").arg(dir).toUtf8()));
        const auto digest=[](const QString &p){QFile f(p);f.open(QIODevice::ReadOnly);return QString::fromLatin1(QCryptographicHash::hash(f.readAll(),QCryptographicHash::Sha256).toHex());};
        const QString home=QStringLiteral("F")+QString(94,QLatin1Char('a')),other=QStringLiteral("F")+QString(94,QLatin1Char('b'));
        DexEngine engine;
        QVERIFY(!engine.setXmzHomeAddress(home));   // no trading wallet folder yet
        QVERIFY(engine.configureDexWallets(dir+"/dex",rpc,digest(rpc),16175,QStringLiteral("--testnet"),helper,digest(helper)));
        engine.dexWallets()->setWaitForTradingKey(false);   // the trading-password flow (wallet made by the helper)
        QTRY_COMPARE_WITH_TIMEOUT(engine.dexWalletStatus().value("state").toString(),QString("ready"),15000);
        QCOMPARE(engine.dexWalletStatus().value("homeAddress").toString(),QString());
        // Without a home wallet nothing is sent
        QVERIFY(!engine.returnXmzHome(""));
        QVERIFY(!QFile::exists(dir+"/sends"));
        // Not an address, an integrated address (106), the trading wallet itself: refused
        for (const auto &bad:{QString("Fshort"),QStringLiteral("F")+QString(105,QLatin1Char('a')),QStringLiteral("F")+QString(93,QLatin1Char('a'))+"0",QString("FTRADING")})
            QVERIFY2(!engine.setXmzHomeAddress(bad),qPrintable(bad));
        QVERIFY(engine.setXmzHomeAddress(home));
        QCOMPARE(engine.xmzHomeAddress(),home);
        QCOMPARE(engine.dexWalletStatus().value("homeAddress").toString(),home);
        // A failed send says so and keeps the error
        put(dir+"/refuse",QByteArray());
        QVERIFY(engine.returnXmzHome(""));
        QCOMPARE(engine.dexWalletStatus().value("lastSend").toMap().value("state").toString(),QString("sending"));
        QTRY_COMPARE_WITH_TIMEOUT(engine.dexWalletStatus().value("lastSend").toMap().value("state").toString(),QString("failed"),15000);
        QCOMPARE(engine.dexWalletStatus().value("lastSend").toMap().value("error").toString(),QString("not enough unlocked money"));
        QFile::remove(dir+"/refuse");
        // A good one: to the home address, with its transaction ID, also after another wallet was "open"
        QTRY_VERIFY_WITH_TIMEOUT(!engine.dexWalletStatus().value("busy").toBool(),15000);
        QVERIFY(engine.returnXmzHome("1.5"));
        QTRY_COMPARE_WITH_TIMEOUT(engine.dexWalletStatus().value("lastSend").toMap().value("state").toString(),QString("sent"),15000);
        const auto last=engine.dexWalletStatus().value("lastSend").toMap();
        QCOMPARE(last.value("to").toString(),home);
        QCOMPARE(last.value("txHashes").toStringList(),QStringList{"ab12cd"});
        QFile sends(dir+"/sends");QVERIFY(sends.open(QIODevice::ReadOnly));
        const auto lines=QString::fromUtf8(sends.readAll()).split('\n',Qt::SkipEmptyParts);
        QCOMPARE(lines.size(),2);
        for (const auto &l:lines) {QVERIFY2(l.contains("\"to\":\""+home+"\""),qPrintable(l));QVERIFY(!l.contains(other));}
        QVERIFY(lines[1].contains("\"atoms\":\"150000000000\""));
        engine.dexWallets()->stopNow();
        // The outcome is kept for after a restart (support asks for the transaction ID)
        DexEngine again;
        QVERIFY(again.configureDexWallets(dir+"/dex",rpc,digest(rpc),16175,QStringLiteral("--testnet"),helper,digest(helper)));
        QCOMPARE(again.dexWalletStatus().value("lastSend").toMap().value("txHashes").toStringList(),QStringList{"ab12cd"});
        QCOMPARE(again.xmzHomeAddress(),home);
    }
    // Trading set-up says why the trading wallet failed (e.g. it could not create its wallet), not
    // "your trading keys were set up with their own password"; only a wrong password is flagged as one
    void tradingSetupSaysWhyTheTradingWalletFailed() {
        QTemporaryDir root;QVERIFY(root.isValid());
        const auto dir=root.path();
        auto put=[](const QString &path,const QByteArray &data){QFile f(path);return f.open(QIODevice::WriteOnly|QIODevice::Truncate) && f.write(data)==data.size()
            && f.setPermissions(QFileDevice::ReadOwner|QFileDevice::WriteOwner|QFileDevice::ExeOwner);};
        const auto rpc=dir+"/monzero-wallet-rpc",helper=dir+"/helper";
        QVERIFY(put(rpc,QByteArray("#!/bin/sh\nport=; prev=\nfor a in \"$@\"; do [ \"$prev\" = --rpc-bind-port ] && port=$a; prev=$a; done\n"
            "echo 'monzero:secret' > \"monzero-wallet-rpc.$port.login\"\nexec sleep 60\n")));
        QVERIFY(put(helper,QByteArray("#!/bin/sh\ncat > /dev/null\n"
            "echo '{\"schema\":\"monzero-xmz-evm-helper-response-v1\",\"ok\":false,\"error\":\"failed to generate wallet keys file wallets/dex.keys.new\"}'\n")));
        const auto digest=[](const QString &p){QFile f(p);f.open(QIODevice::ReadOnly);return QString::fromLatin1(QCryptographicHash::hash(f.readAll(),QCryptographicHash::Sha256).toHex());};
        DexEngine engine;
        QVERIFY(engine.configureDexWallets(dir+"/dex",rpc,digest(rpc),16175,QStringLiteral("--testnet"),helper,digest(helper)));
        engine.dexWallets()->setWaitForTradingKey(false);   // the trading-password flow (wallet made by the helper)
        QTRY_COMPARE_WITH_TIMEOUT(engine.dexWalletStatus().value("state").toString(),QString("failed"),15000);
        QVERIFY(engine.dexWalletStatus().value("error").toString().contains("failed to generate wallet keys file"));
        QVERIFY(engine.setUpTradingKeys("a strong trading password"));
        QTRY_VERIFY_WITH_TIMEOUT(!engine.dexWalletStatus().value("keysBusy").toBool(),10000);
        auto s=engine.dexWalletStatus();
        QVERIFY(s.value("keysExist").toBool());
        QVERIFY2(s.value("keysMessage").toString().contains("trading wallet could not start"),qPrintable(s.value("keysMessage").toString()));
        QVERIFY(s.value("keysMessage").toString().contains("failed to generate wallet keys file"));
        QCOMPARE(s.value("keysPasswordWrong").toBool(),false);
        // A wrong password is one
        QVERIFY(!engine.unlockDexKeys("not the password"));
        s=engine.dexWalletStatus();
        QVERIFY(s.value("keysMessage").toString().contains("check the password"));
        QCOMPARE(s.value("keysPasswordWrong").toBool(),true);
        engine.dexWallets()->stopNow();
    }
    // A wallet RPC that ships with the app but is gone (Windows Defender quarantined Monero's) is
    // reported in the Exchange instead of trading never starting / the XMR pairs silently missing
    void missingWalletRpcIsReported() {
        DexEngine engine;
        engine.setDexWalletRpcMissing("C:\\Monzero\\monzero-wallet-rpc.exe");
        auto s=engine.dexWalletStatus();
        QCOMPARE(s.value("state").toString(),QString("failed"));
        QCOMPARE(s.value("missing").toBool(),true);
        QVERIFY(s.value("error").toString().contains("C:\\Monzero\\monzero-wallet-rpc.exe is missing"));
        engine.setXmrWalletRpcMissing("C:\\Monzero\\monero-wallet-rpc.exe");
        s=engine.xmrWalletStatus();
        QCOMPARE(s.value("state").toString(),QString("unconfigured"));
        QCOMPARE(s.value("missing").toBool(),true);
        QVERIFY(s.value("error").toString().startsWith("Monero (XMR) pairs are unavailable: C:\\Monzero\\monero-wallet-rpc.exe is missing"));
        // Without such a report: as before
        DexEngine plain;
        QCOMPARE(plain.dexWalletStatus().value("state").toString(),QString("unconfigured"));
        QVERIFY(!plain.xmrWalletStatus().contains("missing"));
    }
    void directMarketAmounts() {
        QCOMPARE(DirectMarketJob::pairOf(501000101,1),QString("ETH/SOL"));
        QCOMPARE(DirectMarketJob::pairOf(56,1),QString("BNB/ETH"));
        QCOMPARE(DirectMarketJob::pairOf(97,501000102),QString("BNB/SOL"));
        QCOMPARE(DirectMarketJob::hexToDecimal("0x6f05b59d3b20000"),QString("500000000000000000"));
        QCOMPARE(DirectMarketJob::unitsText("2500000000",9),QString("2.5"));
        QCOMPARE(DirectMarketJob::priceText("2000000000",9,"100000000000000000",18),QString("0.05"));   // 2 SOL for 0.1 ETH
        QVERIFY(DirectMarketJob::priceText("0",9,"1",18).isEmpty());
    }
    void evmOfferAmounts() {
        QCOMPARE(DexEngine::atomic("0.005",18),QString("5000000000000000"));
        QCOMPARE(DexEngine::atomic("11193",11),QString("1119300000000000"));
        QCOMPARE(DexEngine::atomic("0.00000000001",11),QString("1"));
        QCOMPARE(DexEngine::atomic(" 1.5 ",18),QString("1500000000000000000"));
        for (const auto &bad:{"","0","0.000","abc","1e5","-1","1.","1,5","0.000000000001"})
            QVERIFY2(DexEngine::atomic(bad,11).isEmpty(),bad);
        QCOMPARE(EvmMarketJob::weiToCoin("5000000000000000"),QString("0.005"));
        QCOMPARE(EvmMarketJob::weiToCoin("1000000000000000000"),QString("1"));
        QCOMPARE(EvmMarketJob::priceText("5000000000000000","1119300000000000"),QString("0.000000446708"));
        QCOMPARE(EvmMarketJob::priceText("5000000000000000","10000000000000"),QString("0.00005"));
        QVERIFY(EvmMarketJob::priceText("0","1").isEmpty());
        // A part of a partial offer costs its share at the offer's price, rounded for the maker
        const QVariantMap part{{"xmzAtoms","100000000000000"},{"valueWei","1000000007"},{"side","sell-xmz"},{"minXmzAtoms","10000000000000"}};
        QCOMPARE(DexEngine::evmPartValue(part,"33300000000000"),QString("333000003"));
        auto buying=part;buying.insert("side","buy-xmz");
        QCOMPARE(DexEngine::evmPartValue(buying,"33300000000000"),QString("333000002"));
        QCOMPARE(DexEngine::evmPartValue(part,"100000000000000"),QString("1000000007"));
        for (const auto &bad:{"9900000000000","95000000000000","100000000000001"}) QVERIFY2(DexEngine::evmPartValue(part,bad).isEmpty(),bad);
        auto whole=part;whole.remove("minXmzAtoms");
        QVERIFY(DexEngine::evmPartValue(whole,"50000000000000").isEmpty());
    }
    void evmNetworkControlDocument() {
        QVERIFY(sodium_init()>=0);
        unsigned char pk[crypto_sign_PUBLICKEYBYTES],sk[crypto_sign_SECRETKEYBYTES];crypto_sign_keypair(pk,sk);
        const qint64 now=1800000000;
        auto doc=[&](QJsonObject over){
            QJsonObject payload{{"schema","monzero-dex-control-v1"},{"network","bnb-mainnet"},{"sequence",1},{"issuedAt",double(now-60)},
                {"expiresAt",double(now+86400)},{"newTradesEnabled",true},{"maxLtcAtomsPerTrade","100000000000000000"}, // 0.1 BNB in wei
                {"maxXmzAtomsPerTrade","500000000000"},{"maxLtcAtomsPerDay","200000000000000000"}}; // 5 XMZ; 0.2 BNB/day
            for (auto it=over.begin();it!=over.end();++it) payload[it.key()]=it.value();
            const auto body=QJsonDocument(payload).toJson(QJsonDocument::Compact);
            QByteArray m("monzero-dex-control-v1");m.append('\0');m+=body;
            QByteArray sig(crypto_sign_BYTES,'\0');
            crypto_sign_detached(reinterpret_cast<unsigned char *>(sig.data()),nullptr,reinterpret_cast<const unsigned char *>(m.constData()),m.size(),sk);
            return QJsonDocument(QJsonObject{{"payload",QString::fromUtf8(body)},{"signature",QString::fromLatin1(sig.toHex())}}).toJson(QJsonDocument::Compact);
        };
        const QString t1="aaaaaaaa-1111-4111-8111-111111111111",t2="bbbbbbbb-2222-4222-8222-222222222222";
        QTemporaryDir root;QVERIFY(root.isValid());
        DexRiskControl evm;evm.setNetwork("bnb-mainnet");
        QCOMPARE(evm.status().value("controlRequired").toBool(),true);
        QVERIFY(evm.setLedgerFile(root.filePath("evm.json")));
        QVERIFY(evm.setPublicKey(QString::fromLatin1(QByteArray(reinterpret_cast<const char *>(pk),32).toHex())));
        QVERIFY(!evm.refusal(t1,1,1,now).isEmpty()); // fail closed before any document
        QVERIFY(evm.acceptControlDocument(doc({}),now));
        const quint64 bnbCap=100000000000000000ULL; // 0.1 BNB
        QVERIFY(evm.refusal(t1,bnbCap,500000000000ULL,now).isEmpty());       // at the caps
        QVERIFY(!evm.refusal(t1,bnbCap+1,1,now).isEmpty());                  // over BNB per-trade
        QVERIFY(!evm.refusal(t1,1,500000000001ULL,now).isEmpty());          // over XMZ per-trade
        QVERIFY(evm.recordStart(t1,bnbCap,now));
        // Operator stops new trades (higher sequence). The started trade t1 must still pass.
        QVERIFY(evm.acceptControlDocument(doc({{"sequence",2},{"newTradesEnabled",false}}),now));
        QVERIFY(evm.refusal(t1,bnbCap,500000000000ULL,now).isEmpty());      // in-flight: never blocked
        QVERIFY(!evm.refusal(t2,1,1,now).isEmpty());                        // a NEW trade is blocked
        // Error text names BNB, not Litecoin.
        QVERIFY(evm.acceptControlDocument(doc({{"sequence",3}}),now));
        QVERIFY(evm.refusal(t2,bnbCap+1,1,now).contains("BNB"));
        // ...and says how large an order may be, in coins
        QVERIFY(evm.refusal(t2,bnbCap+1,1,now).contains("0.1 BNB"));
        QVERIFY(evm.refusal(t2,1,500000000001ULL,now).contains("5 XMZ"));
        QCOMPARE(DexRiskControl::unitsText(334001336,9),QStringLiteral("0.334001336"));
        QCOMPARE(DexRiskControl::unitsText(2500000000000000ULL,11),QStringLiteral("25000"));
        QCOMPARE(DexRiskControl::unitsText(0,18),QStringLiteral("0"));
        QCOMPARE(DexRiskControl::unitsText(5,8),QStringLiteral("0.00000005"));
        // One gate serves ETH and BNB. Each network's document is polled and kept, so the gate has
        // the right one whichever network is selected (it used to fetch only the first network's
        // document and refuse every trade on the other: "control document is for another network").
        {
            const QString t3="cccccccc-3333-4333-8333-333333333333",t4="dddddddd-4444-4444-8444-444444444444";
            DexRiskControl both;both.setNetwork("eth-mainnet");
            QVERIFY(both.setLedgerFile(root.filePath("both.json")));
            QVERIFY(both.setPublicKey(QString::fromLatin1(QByteArray(reinterpret_cast<const char *>(pk),32).toHex())));
            QVERIFY(!both.acceptControlDocument(doc({}),now));                      // BNB document, not polled: refused
            QVERIFY(both.startPolling("https://127.0.0.1:9/dex/control/eth-mainnet.json"));
            QVERIFY(both.startPolling("https://127.0.0.1:9/dex/control/bnb-mainnet.json"));
            QVERIFY(both.startPolling("https://127.0.0.1:9/dex/control/bnb-mainnet.json"));  // again: nothing new
            QVERIFY(both.acceptControlDocument(doc({{"sequence",4}}),now));         // BNB document while on ETH: kept
            QVERIFY(!both.refusal(t3,1,1,now).isEmpty());                           // ...but ETH still has none
            QVERIFY(both.acceptControlDocument(doc({{"network","eth-mainnet"},{"maxLtcAtomsPerTrade","20000000000000000"},{"maxLtcAtomsPerDay","20000000000000000"}}),now));
            QVERIFY(both.refusal(t3,20000000000000000ULL,1,now).isEmpty());
            QVERIFY(both.recordStart(t3,20000000000000000ULL,now));                 // ETH's day is used up
            QVERIFY(!both.refusal(t4,1,1,now).isEmpty());
            both.setNetwork("bnb-mainnet");
            QVERIFY(both.refusal(t4,bnbCap,1,now).isEmpty());                       // BNB: its own document, its own day
            QVERIFY(!both.acceptControlDocument(doc({{"sequence",3}}),now));        // no rollback on BNB
            QVERIFY(both.acceptControlDocument(doc({{"network","eth-mainnet"},{"sequence",2},{"newTradesEnabled",false}}),now)); // ETH stopped meanwhile
            QVERIFY(both.refusal(t4,bnbCap,1,now).isEmpty());                       // BNB unaffected
            both.setNetwork("eth-mainnet");
            QVERIFY(!both.refusal(t4,1,1,now).isEmpty());                           // ETH is stopped
            QVERIFY(both.refusal(t3,1,1,now).isEmpty());                            // its started trade is not
        }
        sodium_memzero(sk,sizeof sk);
    }
    void liveControlDocumentsOpenBothEvmNetworks() {
        // Against the published documents: MONZERO_TEST_LIVE_CONTROL=<64-hex control public key>
        const auto key=qEnvironmentVariable("MONZERO_TEST_LIVE_CONTROL");
        if (key.isEmpty()) QSKIP("set MONZERO_TEST_LIVE_CONTROL to the pinned control public key");
        QTemporaryDir root;QVERIFY(root.isValid());
        DexRiskControl gate;gate.setNetwork("eth-mainnet");
        QVERIFY(gate.setLedgerFile(root.filePath("live.json")));QVERIFY(gate.setPublicKey(key));
        QVERIFY(gate.startPolling("https://monzero.org/dex/control/eth-mainnet.json"));
        const QString t="eeeeeeee-5555-4555-8555-555555555555";
        QTRY_VERIFY_WITH_TIMEOUT(gate.refusal(t,1,1).isEmpty(),30000);
        // What the wallet does when the user picks BNB after the app started on ETH
        gate.setNetwork("bnb-mainnet");
        QVERIFY(gate.startPolling("https://monzero.org/dex/control/bnb-mainnet.json"));
        QTRY_VERIFY2_WITH_TIMEOUT(gate.refusal(t,4000000000000000ULL,200000000000000ULL).isEmpty(),qPrintable(gate.refusal(t,4000000000000000ULL,200000000000000ULL)),30000);
        gate.setNetwork("eth-mainnet");
        QVERIFY2(gate.refusal(t,1,1).isEmpty(),qPrintable(gate.refusal(t,1,1)));   // straight away: its document was kept
        gate.setNetwork("bnb-mainnet");
        QVERIFY(gate.refusal(t,4000000000000000ULL,200000000000000ULL).isEmpty());
    }
    void tradeFoldersDiscoverOneActiveTrade() {
        DexDeployment::resetForTesting();DexDeployment::lockLitecoinStage(); // ltc-regtest
        QTemporaryDir base;QVERIFY(base.isValid());const auto root=base.filePath("trades");
        const QString a="11111111-1111-4111-8111-111111111111",b="22222222-2222-4222-8222-222222222222",c="33333333-3333-4333-8333-333333333333";
        {DexEngine empty;QVERIFY(empty.openTradeFolders(root));QVERIFY(empty.tradeFolders().isEmpty());QVERIFY(empty.loadedTradeId().isEmpty());}
        QVERIFY(!DexTradeFolders::create(root,"../escape","LTC/XMZ","ltc-regtest","app.json"));
        QVERIFY(!DexTradeFolders::create(root,a,"BTC/XMZ","ltc-regtest","app.json"));
        QVERIFY(!DexTradeFolders::create(root,a,"LTC/XMZ","ltc-regtest","../app.json"));
        QVERIFY(DexTradeFolders::create(root,a,"LTC/XMZ","ltc-regtest","app.json"));
        QVERIFY(!DexTradeFolders::create(root,a,"LTC/XMZ","ltc-regtest","app.json")); // never overwrite
        QVERIFY(!(QFileInfo(QDir(root).filePath(a)).permissions() & (QFile::ReadGroup|QFile::ReadOther)));
        // The single active trade is opened; its (missing) app config is a hard failure, not a silent skip.
        {
            DexEngine one;QVERIFY(one.openTradeFolders(root));QVERIFY(one.loadedTradeId().isEmpty());QCOMPARE(one.tradeFolders().size(),1);
            QCOMPARE(one.tradeFolders().first().toMap().value("state").toString(),QString("load-failed"));
        }
        {DexEngine explicitly;QVERIFY(!explicitly.openTradeFolders(root,a));}
        QVERIFY(DexTradeFolders::create(root,b,"LTC/XMZ","ltc-testnet","app.json")); // other network ignored
        {DexEngine one;QVERIFY(one.openTradeFolders(root));QVERIFY(one.loadedTradeId().isEmpty());}
        QVERIFY(DexTradeFolders::create(root,c,"LTC/XMZ","ltc-regtest","app.json"));
        {
            DexEngine several;QVERIFY(several.openTradeFolders(root)); // two candidates: load nothing, list all
            QVERIFY(several.loadedTradeId().isEmpty());QCOMPARE(several.tradeFolders().size(),3);
            QVERIFY(!several.closeLoadedTrade(true));
        }
        {DexEngine wrong;QVERIFY(!wrong.openTradeFolders(root,b));} // requested trade on another network
        {DexEngine unknown;QVERIFY(!unknown.openTradeFolders(root,"44444444-4444-4444-8444-444444444444"));}
        QVERIFY(!DexTradeFolders::close(root,b+"x"));QVERIFY(DexTradeFolders::close(root,c));QVERIFY(!DexTradeFolders::close(root,c));
        QVERIFY(read(QDir(root).filePath(c+"/trade.json")).contains("\"state\":\"closed\""));
        QVERIFY(save(QDir(root).filePath(a+"/trade.json"),"{broken"));
        {
            DexEngine invalid;QVERIFY(invalid.openTradeFolders(root));QVERIFY(invalid.loadedTradeId().isEmpty());
            QStringList states;for (const auto &t:invalid.tradeFolders()) states<<t.toMap().value("state").toString();
            QCOMPARE(states,(QStringList{"invalid","active","closed"}));
        }
        QVERIFY(QDir(root).exists(a) && QDir(root).exists(c)); // nothing deleted
        DexDeployment::resetForTesting();
    }
    void preparedTradeReviewRejectsWithoutSideEffects() {
        QTemporaryDir temporary;QVERIFY(temporary.isValid());
        const auto root=temporary.filePath("trades");
        DexEngine engine;QVERIFY(engine.openTradeFolders(root));
        QVERIFY(engine.reviewLitecoinTradeSetup(temporary.filePath("missing.json")).isEmpty());
        QVERIFY(engine.reviewLitecoinTradeSetup("relative.json").isEmpty());
        QVERIFY(!engine.importLitecoinTradeSetup(temporary.filePath("missing.json"),QString(64,'a'),true));
        QVERIFY(!engine.importLitecoinTradeSetup(temporary.filePath("missing.json"),QString(64,'a'),false));
        QVERIFY(!QFileInfo::exists(root));
        QVERIFY(!engine.litecoinAppStatus().value("configured").toBool());
    }
    void preparedTradeBindingsSurviveCloseAndRejectChangedSetup() {
        QTemporaryDir temporary;QVERIFY(temporary.isValid());
        LitecoinAppConfig original,reordered,changed;
        original.sources.insert("/local/app.json","app");original.sources.insert("/local/quote.json","quote");
        reordered.sources.insert("/local/quote.json","quote");reordered.sources.insert("/local/app.json","app");
        QCOMPARE(original.digest(),reordered.digest());
        changed=original;changed.sources["/local/quote.json"]="changed";QVERIFY(changed.digest()!=original.digest());
        changed=original;changed.sources.insert("/local/other.json","app");QVERIFY(changed.digest()!=original.digest());
        const auto root=temporary.filePath("trades"),app=temporary.filePath("app.json");
        const QString id="11111111-1111-4111-8111-111111111111";
        QVERIFY(!DexTradeFolders::create(root,id,"LTC/XMZ","ltc-regtest",app,"invalid"));
        QVERIFY(!QFileInfo::exists(root));
        QVERIFY(DexTradeFolders::create(root,id,"LTC/XMZ","ltc-regtest",app,original.digest()));
        QVERIFY(!DexTradeFolders::create(root,id,"LTC/XMZ","ltc-regtest",app,changed.digest()));
        QCOMPARE(DexTradeFolders::scan(root).first().setupDigest,original.digest());
        {DexEngine engine;QVERIFY(engine.openTradeFolders(root));QVERIFY(engine.loadedTradeId().isEmpty());
         QCOMPARE(engine.tradeFolders().first().toMap().value("state").toString(),QString("load-failed"));}
        QVERIFY(DexTradeFolders::close(root,id));
        const auto closed=DexTradeFolders::scan(root).first();
        QCOMPARE(closed.setupDigest,original.digest());QCOMPARE(closed.state,QString("closed"));
    }
    void lightFundingSetupIsImmutableAndUnconfiguredActionsReject() {
        DexEngine engine;QVERIFY(!engine.useLitecoinLightWallet());QVERIFY(!engine.queryLitecoinLightTerms());
        QVERIFY(!engine.prepareLitecoinLightFunding("1000",1));QVERIFY(!engine.reopenLitecoinLightFunding());
        QVERIFY(!engine.reviewLitecoinLightSignature());QVERIFY(!engine.signLitecoinLightFunding(QString(64,'a'),"fixture"));
        QVERIFY(!engine.reviewLitecoinLightSend());QVERIFY(!engine.sendLitecoinLightFunding(QString(64,'a')));
        QVERIFY(!engine.observeLitecoinLightFunding());QVERIFY(!engine.reviewLitecoinLightRetry());QVERIFY(!engine.retryLitecoinLightFunding(QString(64,'a')));
        QTemporaryDir root;QVERIFY(root.isValid());const QString wallet=root.filePath("wallet.json"),other=root.filePath("other.json");
        for(const auto &path:{wallet,other}){QFile f(path);QVERIFY(f.open(QIODevice::WriteOnly));QCOMPARE(f.write("{}"),qint64(2));QVERIFY(f.setPermissions(QFile::ReadOwner|QFile::WriteOwner));}
        const auto trade=QUuid::createUuid().toString(QUuid::WithoutBraces);
        const QJsonObject context{{"schema","monzero-private-ltc-light-dex-v1"},{"tradeId",trade},{"metadataDirectory",root.path()},
            {"snapshotDirectory",root.path()},{"pins",QJsonArray{}},{"policy",QJsonObject{{"ltc_network","ltc-regtest"}}}};
        const auto path=LitecoinLightFundingSetup::retain(context,wallet);QVERIFY(!path.isEmpty());
        const auto bytes=LitecoinJournalProtocol::privateConfig(path,4096);QVERIFY(!bytes.isEmpty());
        QCOMPARE(LitecoinLightFundingSetup::retain(context,wallet),path);
        QVERIFY(LitecoinLightFundingSetup::retain(context,other).isEmpty());
        QCOMPARE(LitecoinJournalProtocol::privateConfig(path,4096),bytes);
        auto bad=context;bad.insert("tradeId","../elsewhere");QVERIFY(LitecoinLightFundingSetup::retain(bad,wallet).isEmpty());
    }
    void lightFundingContextRetainsIntentAndClaim() {
        using namespace LitecoinLightFundingContext;
        QTemporaryDir root;QVERIFY(root.isValid());const auto trade=QUuid::createUuid().toString(QUuid::WithoutBraces);
        const QString digest(64,'a'),txid(64,'b');Retained state;
        const QJsonObject payment{{"address","public-fixture"},{"amountAtomic","1000"},{"feeAtomic","10"},
            {"minimumChangeAtomic","100"},{"minimumConfirmations",1}};
        const QJsonObject review{{"signingCommitment",QString(64,'c')},{"changeAddress",QJsonValue::Null}};
        QVERIFY(access(root.path(),trade,digest,state));QVERIFY(state.payment.isEmpty());
        QVERIFY(!access(root.path(),trade,digest,state,payment,review,txid)); // Intent must predate the result.
        QVERIFY(access(root.path(),trade,digest,state,payment));QCOMPARE(state.payment,payment);QVERIFY(state.review.isEmpty());
        QVERIFY(access(root.path(),trade,digest,state,payment));
        auto different=payment;different.insert("feeAtomic","11");
        QVERIFY(!access(root.path(),trade,digest,state,different));
        QVERIFY(!access(root.path(),trade,QString(64,'d'),state));
        QVERIFY(access(root.path(),trade,digest,state,payment,review,txid));
        Retained restarted;QVERIFY(access(root.path(),trade,digest,restarted));
        QCOMPARE(restarted.payment,payment);QCOMPARE(restarted.review,review);QCOMPARE(restarted.txid,txid);
        QVERIFY(access(root.path(),trade,digest,state,payment,review,txid));
        QVERIFY(!access(root.path(),trade,digest,state,payment,review,QString(64,'e')));
        auto changed=review;changed.insert("signingCommitment",QString(64,'f'));
        QVERIFY(!access(root.path(),trade,digest,state,payment,changed,txid));
        const auto base=root.path()+"/ltc-light-dex-ui-"+trade;
        QFile record(base+"-payment.json");QVERIFY(record.open(QIODevice::ReadOnly));const auto bytes=record.readAll();record.close();
        QVERIFY(record.setPermissions(QFile::ReadOwner|QFile::WriteOwner|QFile::ReadGroup));
        QVERIFY(!access(root.path(),trade,digest,state));QVERIFY(record.setPermissions(QFile::ReadOwner|QFile::WriteOwner));
        QVERIFY(record.open(QIODevice::WriteOnly|QIODevice::Truncate));record.close();
        QVERIFY(!access(root.path(),trade,digest,state,payment)); // Partial records are never repaired silently.
        QVERIFY(record.open(QIODevice::WriteOnly));QCOMPARE(record.write(bytes),qint64(bytes.size()));record.close();
        QVERIFY(access(root.path(),trade,digest,state));
        QVERIFY(record.remove());QVERIFY(!access(root.path(),trade,digest,state)); // Orphan review.
        QVERIFY(!access(root.path(),trade,digest,state,payment));
        QCOMPARE(state.payment,payment); // A failed read never replaces the last known context.
    }
    void bchDesktopWalletBindingRequiresAdmissionAndImmutableSource() {
        Fixture fixture;QVERIFY(fixture.create());fixture.config["role"]="bch-funder";QVERIFY(fixture.writeConfig());
        const auto root=fixture.directory.path(),metadata=fixture.config.value("metadataDirectory").toString();
        QVERIFY(QDir().mkpath(metadata));QVERIFY(QFile::setPermissions(metadata,QFile::ReadOwner|QFile::WriteOwner|QFile::ExeOwner));
        const auto walletPath=fixture.directory.filePath("wallet.json"),launcher=fixture.directory.filePath("launcher.json");
        const QJsonObject account{{"schema","monzero-bch-public-account-v1"},{"network","regtest"},{"account",0},
            {"masterFingerprint","00000000"},{"accountXpub","metadata-only-fixture"}};
        const QJsonObject wallet{{"schema","monzero-private-bch-light-v1"},{"network","regtest"},{"cacheDirectory",root},
            {"maximumHeight",1000},{"endpoint",QJsonObject{{"host","localhost"},{"port",12345}}},
            {"wallet",QJsonObject{{"account",account},{"vault",QJsonObject{{"directory",root},{"walletId",QUuid::createUuid().toString(QUuid::WithoutBraces)}}},
                {"spendDirectory",root},{"addressBookDirectory",root}}}};
        QVERIFY(save(walletPath,QJsonDocument(wallet).toJson(QJsonDocument::Compact)));
        const QJsonObject wrapper{{"schema","monzero-private-bch-light-launcher-v1"},{"helper",fixture.helper},
            {"helperDigest",fixture.config.value("helperDigest")},{"configFile",walletPath}};
        QVERIFY(save(launcher,QJsonDocument(wrapper).toJson(QJsonDocument::Compact)));
        DexEngine engine;QVERIFY(!engine.useBchLightWallet());QVERIFY(!engine.selectBchLightFundingSource());
        QVERIFY(!engine.queryBchLightTerms());QVERIFY(!engine.prepareBchLightFunding("1000",1));
        QVERIFY(!engine.reviewBchLightSignature());QVERIFY(!engine.signBchLightFunding(QString(64,'a'),"fixture"));
        QVERIFY(!engine.reviewBchLightRecovery());QVERIFY(!engine.retainBchLightRecovery(QString(64,'a')));
        QVERIFY(!engine.reviewBchLightSend());QVERIFY(!engine.sendBchLightFunding(QString(64,'a')));
        QVERIFY(!engine.observeBchLightFunding());QVERIFY(!engine.reviewBchLightRetry());
        QVERIFY(!engine.retryBchLightFunding(QString(64,'a')));QVERIFY(!engine.reconcileBchLightAcknowledgement());
        QVERIFY(engine.configureLightWallet("bch",launcher));
        QVERIFY(engine.configureLightWalletSetup(fixture.helper,fixture.config.value("helperDigest").toString()));
        QVERIFY(engine.configureBchAdmission(fixture.path));QVERIFY(!engine.useBchLightWallet());
        QVERIFY(engine.requestBchAdmissionCheck());QVERIFY(!engine.useBchLightWallet());
        QTRY_COMPARE(engine.bchAdmissionStatus().value("state").toString(),QString("admitted"));
        QVERIFY(engine.bchLightFundingStatus().value("selectionAvailable").toBool());
        bool reentered=false;QObject::connect(&engine,&DexEngine::bchLightFundingChanged,&engine,[&]{
            if(engine.bchLightFundingStatus().value("busy").toBool() && engine.selectBchLightFundingSource())reentered=true;
        });
        QVERIFY(engine.useBchLightWallet());QVERIFY(!reentered);QVERIFY(!engine.useBchLightWallet());
        QVERIFY(engine.bchLightFundingStatus().value("contextReady").toBool());
        const auto selected=metadata+"/"+fixture.config.value("tradeId").toString()+".bch-light-wallet.json";
        const auto bytes=read(selected);QVERIFY(!bytes.isEmpty());
        auto context=QJsonDocument::fromJson(bytes).object();QCOMPARE(context.take("walletConfigFile").toString(),walletPath);
        QCOMPARE(BchLightFundingSetup::retain(context,walletPath),selected);
        const auto other=fixture.directory.filePath("other-wallet.json");QVERIFY(save(other,read(walletPath)));
        QVERIFY(BchLightFundingSetup::retain(context,other).isEmpty());QCOMPARE(read(selected),bytes);
        auto wrong=context;wrong.remove("admittedAt");wrong["extra"]=1;
        QVERIFY(BchLightFundingSetup::retain(wrong,walletPath).isEmpty());
        const auto walletBytes=read(walletPath);QVERIFY(save(walletPath,walletBytes+" "));
        QVERIFY(!engine.bchLightFundingStatus().value("contextReady").toBool());
        QCOMPARE(engine.bchLightFundingStatus().value("state").toString(),QString("context-mismatch"));
        QVERIFY(!engine.selectBchLightFundingSource());QVERIFY(save(walletPath,walletBytes));
        QVERIFY(engine.bchLightFundingStatus().value("contextReady").toBool());
        const auto admission=read(fixture.path);QVERIFY(save(fixture.path,admission+" "));
        QVERIFY(!engine.bchLightFundingStatus().value("contextReady").toBool());QVERIFY(!engine.selectBchLightFundingSource());
        QVERIFY(!engine.observeBchLightFunding());QCOMPARE(read(selected),bytes);
        QVERIFY(save(fixture.path,admission));QVERIFY(engine.bchLightFundingStatus().value("contextReady").toBool());
        // Admission refresh temporarily disables all funding calls. A successful
        // recheck restores the existing binding without creating a second one.
        QVERIFY(engine.requestBchAdmissionCheck());QVERIFY(!engine.selectBchLightFundingSource());
        QTRY_COMPARE(engine.bchAdmissionStatus().value("state").toString(),QString("admitted"));
        QVERIFY(engine.bchLightFundingStatus().value("contextReady").toBool());QCOMPARE(read(selected),bytes);
    }
    void bchLightContextRequiresValidatedFunderStatus() {
        Fixture fixture;QVERIFY(fixture.create());fixture.config["role"]="bch-funder";QVERIFY(fixture.writeConfig());
        BchAdmissionJob job;QVERIFY(job.configure(fixture.path));QVERIFY(job.lightFundingContext().isEmpty());
        QVERIFY(job.review());QVERIFY(job.lightFundingContext().isEmpty());
        QTRY_COMPARE(job.status().value("state").toString(),QString("reviewed"));
        QVERIFY(job.lightFundingContext().isEmpty());
        QVERIFY(job.submit(job.status().value("review").toMap().value("commitment").toString()));
        QTRY_COMPARE(job.status().value("state").toString(),QString("admitted"));
        QVERIFY(job.lightFundingContext().isEmpty()); // Submit is not a checked historical status.
        QVERIFY(job.refresh());QVERIFY(job.lightFundingContext().isEmpty());
        QTRY_COMPARE(job.status().value("state").toString(),QString("admitted"));
        auto expected=fixture.config;expected.remove("helper");expected.remove("helperDigest");expected.remove("role");
        expected["schema"]="monzero-private-bch-light-dex-v1";
        QCOMPARE(job.lightFundingContext(),expected);QCOMPARE(expected.size(),10);
        const auto original=read(fixture.path);QVERIFY(save(fixture.path,original+" "));
        QVERIFY(job.lightFundingContext().isEmpty());QVERIFY(save(fixture.path,original));QCOMPARE(job.lightFundingContext(),expected);
        const auto quotePath=fixture.config.value("quoteFile").toString();const auto quoteBytes=read(quotePath);
        QVERIFY(save(quotePath,quoteBytes+" "));QVERIFY(job.lightFundingContext().isEmpty());QVERIFY(save(quotePath,quoteBytes));
        Fixture native;QVERIFY(native.create());BchAdmissionJob nativeJob;QVERIFY(nativeJob.configure(native.path));
        QVERIFY(nativeJob.refresh());QTRY_COMPARE(nativeJob.status().value("state").toString(),QString("admitted"));
        QVERIFY(nativeJob.lightFundingContext().isEmpty());
    }
    void lightWalletFundingSelectionAndLease_data() {
        QTest::addColumn<QString>("coin");
        QTest::newRow("ltc")<<QString("ltc");
        QTest::newRow("bch")<<QString("bch");
    }
    void lightWalletFundingSelectionAndLease() {
        QFETCH(QString,coin);
        QTemporaryDir root;QVERIFY(root.isValid());
        const auto write=[&](const QString &path,const QByteArray &bytes,QFile::Permissions mode) {
            QFile f(path);return f.open(QIODevice::WriteOnly|QIODevice::Truncate) && f.write(bytes)==bytes.size() && f.setPermissions(mode);
        };
        const auto privateMode=QFile::ReadOwner|QFile::WriteOwner;
        const QString helper=root.filePath("helper");const QByteArray executable("#!/bin/sh\nexit 1\n");
        QVERIFY(write(helper,executable,privateMode|QFile::ExeOwner));
        const auto digest=QString::fromLatin1(QCryptographicHash::hash(executable,QCryptographicHash::Sha256).toHex());
        const QString path=root.filePath("wallet.json"),launcher=root.filePath("launcher.json");
        const QJsonObject account{{"schema",QString("monzero-%1-public-account-v1").arg(coin)},{"network","regtest"},{"account",0},
            {"masterFingerprint","00000000"},{"accountXpub","metadata-only-fixture"}};
        const QJsonObject vault{{"directory",root.path()},{"walletId",QUuid::createUuid().toString(QUuid::WithoutBraces)}};
        const QJsonObject config{{"schema",QString("monzero-private-%1-light-v1").arg(coin)},{"network","regtest"},{"cacheDirectory",root.path()},
            {"maximumHeight",1000},{"endpoint",QJsonObject{{"host","localhost"},{"port",12345}}},
            {"wallet",QJsonObject{{"account",account},{"vault",vault},{"spendDirectory",root.path()},{"addressBookDirectory",root.path()}}}};
        const auto bytes=QJsonDocument(config).toJson(QJsonDocument::Compact);
        QVERIFY(write(path,bytes,privateMode));
        const auto wrapper=QJsonDocument(QJsonObject{{"schema",QString("monzero-private-%1-light-launcher-v1").arg(coin)},
            {"helper",helper},{"helperDigest",digest},{"configFile",path}}).toJson(QJsonDocument::Compact);
        QVERIFY(write(launcher,wrapper,privateMode));
        LitecoinLightJob job(coin);QVERIFY(job.configure(launcher,helper,digest));
        QString selected,program,pin;QByteArray selectedBytes;
        QVERIFY(job.fundingConfiguration(selected,selectedBytes,program,pin,coin));
        QCOMPARE(selected,path);QCOMPARE(selectedBytes,bytes);QCOMPARE(program,helper);QCOMPARE(pin,digest);
        QVERIFY(!job.fundingConfiguration(selected,selectedBytes,program,pin,coin=="ltc"?"bch":"ltc"));
        QVERIFY(!job.fundingConfiguration(selected,selectedBytes,program,pin,"btc"));
        QCOMPARE(job.fundingConfiguration(selected,selectedBytes,program,pin),coin=="ltc");
        QObject owner,other;QVERIFY(job.acquireFunding(&owner,coin));QVERIFY(!job.acquireFunding(&other,coin));
        QVERIFY(job.status().value("busy").toBool());QVERIFY(job.status().value("dexFundingBusy").toBool());
        QVERIFY(!job.status().value("walletReceiveAvailable").toBool());
        QVERIFY(!job.receiveCurrentWallet());QVERIFY(!job.refreshWallet(2,10,50));QVERIFY(!job.loadPaymentRequests());
        QVERIFY(job.fundingConfiguration(selected,selectedBytes,program,pin,coin));
        job.releaseFunding(&other);QVERIFY(job.status().value("busy").toBool());
        job.releaseFunding(&owner);QVERIFY(!job.status().value("busy").toBool());
        QVERIFY(write(launcher,wrapper+" ",privateMode));
        QVERIFY(!job.fundingConfiguration(selected,selectedBytes,program,pin,coin));
        QVERIFY(selected.isEmpty() && selectedBytes.isEmpty() && program.isEmpty() && pin.isEmpty());
        QVERIFY(!job.acquireFunding(&owner,coin));QVERIFY(write(launcher,wrapper,privateMode));
        QVERIFY(write(path,bytes+" ",privateMode));QVERIFY(!job.fundingConfiguration(selected,selectedBytes,program,pin,coin));
        QVERIFY(write(path,bytes,privateMode));QVERIFY(job.fundingConfiguration(selected,selectedBytes,program,pin,coin));
        QVERIFY(write(helper,executable+"# changed\n",privateMode|QFile::ExeOwner));
        QVERIFY(!job.fundingConfiguration(selected,selectedBytes,program,pin,coin));
    }
    void helperUpgradeRequiresBoundReviewAndPreservesOriginal() {
        QTemporaryDir root;QVERIFY(root.isValid());
        QSettings originalSettings(QSettings::IniFormat,QSettings::UserScope,"Monzero","LightWalletFolders");
        auto oldSettingsRoot=QFileInfo(originalSettings.fileName()).dir();QVERIFY(oldSettingsRoot.cdUp());
        struct RestoreSettings {QString path;~RestoreSettings(){QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,path);}} restoreSettings{oldSettingsRoot.absolutePath()};
        QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,root.path()+"/preferences");
        const auto makeHelper=[&](const QString &name,const QByteArray &bytes) {
            QFile file(root.filePath(name));if(!file.open(QIODevice::WriteOnly))return QString{};
            file.write(bytes);file.close();file.setPermissions(QFile::ReadOwner|QFile::ExeOwner);return file.fileName();
        };
        const auto old=makeHelper("old","#!/bin/sh\nexit 91\n");
        const auto installed=makeHelper("installed","#!/bin/sh\nexit 92\n");
        const auto fingerprint=[](const QString &p){QFile f(p);f.open(QIODevice::ReadOnly);return LightWalletHelperUpgrade::hash(f.readAll());};
        const auto oldDigest=fingerprint(old),newDigest=fingerprint(installed);
        for(const auto &coin:QStringList{"ltc","btc","bch","doge"}) {
            const auto launcher=LightWalletSetup::prepare(coin,"regtest",root.path(),old,oldDigest,{},0);
            QVERIFY(!launcher.isEmpty());const auto directory=QFileInfo(launcher).absolutePath();
            const auto original=LitecoinJournalProtocol::privateConfig(launcher);
            const auto config=QJsonDocument::fromJson(original).object().value("configFile").toString();
            const auto settings=LitecoinJournalProtocol::privateConfig(config);
            const auto review=LightWalletHelperUpgrade::review(coin,directory,installed,newDigest);
            QVERIFY(!review.isEmpty());
            QVERIFY(LightWalletHelperUpgrade::apply(coin,directory,installed,newDigest,QString(64,'0')).isEmpty());
            QCOMPARE(LightWalletHelperUpgrade::selected(directory,installed,newDigest),launcher);
            QFile changed(config);QVERIFY(changed.open(QIODevice::WriteOnly|QIODevice::Truncate));
            auto value=QJsonDocument::fromJson(settings).object();value["accountIndex"]=1;changed.write(QJsonDocument(value).toJson(QJsonDocument::Compact));changed.close();
            QVERIFY(LightWalletHelperUpgrade::apply(coin,directory,installed,newDigest,review.value("commitment").toString()).isEmpty());
            QVERIFY(changed.open(QIODevice::WriteOnly|QIODevice::Truncate));changed.write(settings);changed.close();
            const auto migrated=LightWalletHelperUpgrade::apply(coin,directory,installed,newDigest,review.value("commitment").toString());
            QVERIFY(!migrated.isEmpty());QCOMPARE(LightWalletHelperUpgrade::selected(directory,installed,newDigest),migrated);
            QCOMPARE(LightWalletHelperUpgrade::apply(coin,directory,installed,newDigest,review.value("commitment").toString()),migrated);
            LitecoinLightJob job(coin);QVERIFY(job.configure(migrated,installed,newDigest));
            QCOMPARE(job.status().value("state").toString(),QString("setup-ready"));QVERIFY(!job.status().value("busy").toBool());
            QCOMPARE(LitecoinJournalProtocol::privateConfig(launcher),original);QCOMPARE(LitecoinJournalProtocol::privateConfig(config),settings);
            {
                DexEngine engine;QVERIFY(engine.configureLightWalletSetup(installed,newDigest));
                QCOMPARE(engine.reviewLightWalletHelperUpgrade(coin,directory),review.toVariantMap());
                QVERIFY(!engine.upgradeLightWalletHelper(coin,directory,QString(64,'0')));
                QVERIFY(engine.upgradeLightWalletHelper(coin,directory,review.value("commitment").toString()));
                QCOMPARE(engine.lightWallets().value(coin).toMap().value("walletFolder").toString(),directory);
            }
            {
                DexEngine restarted;QVERIFY(restarted.configureLightWalletSetup(installed,newDigest));
                QCOMPARE(restarted.lightWallets().value(coin).toMap().value("state").toString(),QString("setup-ready"));
                QVERIFY(!restarted.lightWalletSetupNotices().contains(coin));
            }
            QFile damaged(migrated);QVERIFY(damaged.open(QIODevice::WriteOnly|QIODevice::Truncate));damaged.write("{}");damaged.close();
            QVERIFY(LightWalletHelperUpgrade::apply(coin,directory,installed,newDigest,review.value("commitment").toString()).isEmpty());
            QCOMPARE(LightWalletHelperUpgrade::selected(directory,installed,newDigest),migrated);
            LitecoinLightJob reject(coin);QVERIFY(!reject.configure(migrated,installed,newDigest));
        }
    }
    void localWalletFoldersPersistAndReattachWithoutExecutingHelper() {
        QTemporaryDir root;QVERIFY(root.isValid());
        QSettings original(QSettings::IniFormat,QSettings::UserScope,"Monzero","LightWalletFolders");
        auto oldRoot=QFileInfo(original.fileName()).dir();QVERIFY(oldRoot.cdUp());
        struct RestoreSettingsPath {QString path;~RestoreSettingsPath(){QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,path);}} restore{oldRoot.absolutePath()};
        QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,root.path()+"/preferences");
        const auto helper=root.filePath("helper");QFile executable(helper);QVERIFY(executable.open(QIODevice::WriteOnly));
        const QByteArray bytes="#!/bin/sh\nexit 91\n";QCOMPARE(executable.write(bytes),qint64(bytes.size()));executable.close();
        QVERIFY(executable.setPermissions(QFile::ReadOwner|QFile::ExeOwner));
        const auto digest=QString::fromLatin1(QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex());
        QVariantMap folders;
        {
            DexEngine first;QVERIFY(first.configureLightWalletSetup(helper,digest));
            for(const auto &coin:QStringList{"ltc","btc","bch","doge"}) {
                QVERIFY(first.prepareLocalLightWallet(coin,"regtest",root.path(),QString{},0));
                const auto state=first.lightWallets().value(coin).toMap();
                QVERIFY(state.value("setupConfigured").toBool());QVERIFY(!state.value("busy").toBool());
                folders.insert(coin,state.value("walletFolder"));
            }
            QVERIFY(first.lightWalletSetupNotices().isEmpty());
        }
        QSettings saved(QSettings::IniFormat,QSettings::UserScope,"Monzero","LightWalletFolders");saved.sync();
        QCOMPARE(saved.allKeys().size(),4);
        for(auto it=folders.cbegin();it!=folders.cend();++it) QCOMPARE(saved.value("wallets/"+it.key()),it.value());
        {
            DexEngine restarted;QVERIFY(restarted.configureLightWalletSetup(helper,digest));
            for(auto it=folders.cbegin();it!=folders.cend();++it) {
                const auto state=restarted.lightWallets().value(it.key()).toMap();
                QCOMPARE(state.value("walletFolder"),it.value());QCOMPARE(state.value("state").toString(),QString("setup-ready"));
                QVERIFY(!state.value("busy").toBool());QVERIFY(!state.value("recoveryVisible").toBool());
                QVERIFY(QDir(it.value().toString()+"/vaultDirectory").isEmpty());
            }
            QVERIFY(restarted.lightWalletSetupNotices().isEmpty());
        }
        // Reopen from disk in a separate process, not just a new QObject.
        QProcess fresh;
        fresh.start(QCoreApplication::applicationFilePath(),{"--light-wallet-folders-fixture",root.path()+"/preferences",helper,digest});
        QVERIFY(fresh.waitForFinished(10000));QCOMPARE(fresh.exitCode(),0);QVERIFY(fresh.readAllStandardError().isEmpty());
        const auto restored=QJsonDocument::fromJson(fresh.readAllStandardOutput()).object();
        QCOMPARE(restored.size(),4);
        for(auto it=folders.cbegin();it!=folders.cend();++it) {
            const auto state=restored.value(it.key()).toObject();
            QCOMPARE(state.value("walletFolder").toString(),it.value().toString());
            QCOMPARE(state.value("state").toString(),QString("setup-ready"));
            QVERIFY(!state.value("busy").toBool());QVERIFY(!state.value("recoveryVisible").toBool());
        }
        saved.setValue("wallets/btc",root.filePath("missing"));saved.sync();
        {
            DexEngine missing;QVERIFY(missing.configureLightWalletSetup(helper,digest));
            QVERIFY(!missing.lightWallets().value("btc").toMap().value("configured").toBool());
            QVERIFY(missing.lightWalletSetupNotices().contains("btc"));
            QVERIFY(missing.lightWallets().value("ltc").toMap().value("configured").toBool());
            QVERIFY(missing.openLocalLightWallet("btc",folders.value("btc").toString()));
            QVERIFY(!missing.lightWalletSetupNotices().contains("btc"));
        }
        // Explicit startup selection wins over even an invalid remembered path.
        saved.setValue("wallets/btc",root.filePath("missing"));saved.sync();
        {
            DexEngine explicitWallet;QVERIFY(explicitWallet.configureLightWallet("btc",folders.value("btc").toString()+"/launcher.json"));
            QVERIFY(explicitWallet.configureLightWalletSetup(helper,digest));QVERIFY(!explicitWallet.lightWalletSetupNotices().contains("btc"));
        }
        const auto launcher=folders.value("doge").toString()+"/launcher.json";
        QFile config(launcher);QVERIFY(config.open(QIODevice::ReadOnly));auto wrapper=QJsonDocument::fromJson(config.readAll()).object();config.close();
        const auto alternate=root.filePath("alternate-helper");QVERIFY(QFile::copy(helper,alternate));
        wrapper.insert("helper",alternate);QVERIFY(config.open(QIODevice::WriteOnly|QIODevice::Truncate));config.write(QJsonDocument(wrapper).toJson(QJsonDocument::Compact));config.close();
        DexEngine substituted;QVERIFY(substituted.configureLightWalletSetup(helper,digest));
        QVERIFY(!substituted.lightWallets().value("doge").toMap().value("configured").toBool());
        QVERIFY(substituted.lightWalletSetupNotices().contains("doge"));
    }
    void bchNativeObservationRequiresSavedProofAndFreshCheck() {
        Fixture fixture;QVERIFY(fixture.create());fixture.config["role"]="bch-funder";
        const QByteArray helper=R"PY(#!/usr/bin/python3
import json,pathlib,sys,time,hashlib
request=json.load(sys.stdin);root=pathlib.Path(__file__).parent
assert set(request)=={'schema','requestId'}
with (root/'calls').open('a') as f:f.write(sys.argv[1]+'\n')
c=json.loads((root/'config.json').read_text());terms=json.loads(pathlib.Path(c['quoteFile']).read_text())['terms']
context={'bchFundingOutpoint':'a'*64+':0','destination':'B'*95,'admission':'1'*64,'agreement':'4'*64}
details={'schema':'monzero-bch-native-proof-review-v1','action':'retain-native-payment-proof',
 'swapId':c['tradeId'],'quote':list(bytes.fromhex(c['quoteCommitment'])),'agreement':[68]*32,'admission':[17]*32,
 'bchFundingOutpoint':context['bchFundingOutpoint'],'genesis':terms['xmzGenesis'],'destination':context['destination'],
 'amountAtoms':terms['xmzAtoms'],'txid':'b'*64,'message':[2]*32,'signature':[3]*32}
compact=lambda v:json.dumps(v,sort_keys=True,separators=(',',':')).encode()
review={'details':details,'commitment':hashlib.sha256(b'monzero-bch-native-proof-review-v1\0'+compact(details)).hexdigest()}
base={'requestId':request['requestId'],'tradeId':c['tradeId'],'executable':False,'chainObserved':False}
time.sleep(0.05)
if sys.argv[1]=='--native-proof-context-stdio-v1':base.update(schema='monzero-bch-native-proof-context-response-v1',context=context)
elif sys.argv[1]=='--native-proof-status-stdio-v1':base.update(schema='monzero-bch-native-proof-status-response-v1',review=review,receipt={'state':'retained','receivedAt':str(c['admittedAt'])})
elif sys.argv[1]=='--native-observation-stdio-v1':
 base.update(schema='monzero-bch-native-observation-response-v1',chainObserved=True,review=review,
  observation={'state':'confirmed','txid':details['txid'],'destination':details['destination'],
   'amountAtoms':details['amountAtoms'],'genesis':details['genesis'],'tip':'c'*64,'height':'8','tipHeight':'10',
   'confirmations':'3','observedAt':str(int(time.time()))})
else:sys.exit(1)
sys.stdout.buffer.write(compact(base))
)PY";
        QVERIFY(save(fixture.helper,helper,true));fixture.config["helperDigest"]=QString::fromLatin1(QCryptographicHash::hash(helper,QCryptographicHash::Sha256).toHex());QVERIFY(fixture.writeConfig());
        const auto proof=fixture.directory.filePath("proof.json"),observer=fixture.directory.filePath("observer.json");
        QVERIFY(save(proof,QJsonDocument(QJsonObject{{"schema","monzero-private-bch-native-proof-v1"},
            {"admissionConfigFile",fixture.path},{"peerMessageFile",fixture.directory.filePath("absent-peer")}}).toJson(QJsonDocument::Compact)));
        QVERIFY(save(observer,QJsonDocument(QJsonObject{{"schema","monzero-private-bch-native-observation-v1"},
            {"admissionConfigFile",fixture.path},{"nativeRpcFile",fixture.directory.filePath("absent-rpc")}}).toJson(QJsonDocument::Compact)));
        DexEngine engine;QVERIFY(engine.configureBchNativeProof(proof));QVERIFY(engine.configureBchNativeObservation(observer));
        QVERIFY(!engine.requestBchNativeObservation());QVERIFY(!QFile::exists(fixture.log));
        engine.requestBchStartupChecks();QVERIFY(!engine.requestBchNativeObservation());
        QTRY_COMPARE(engine.bchNativeProofStatus().value("state").toString(),QString("saved"));
        QCOMPARE(read(fixture.log),QByteArray("--native-proof-context-stdio-v1\n--native-proof-status-stdio-v1\n"));
        QVERIFY(engine.requestBchNativeObservation());QVERIFY(!engine.requestBchNativeProofCheck());
        QTRY_COMPARE(engine.bchNativeObservationStatus().value("state").toString(),QString("confirmed"));
        QVERIFY(engine.bchNativeObservationStatus().value("chainObserved").toBool());
        QVERIFY(engine.requestBchNativeProofCheck());QVERIFY(!engine.bchNativeObservationStatus().value("chainObserved").toBool());
        QTRY_COMPARE(engine.bchNativeProofStatus().value("state").toString(),QString("saved"));
        QVERIFY(engine.bchNativeObservationStatus().value("observation").toMap().isEmpty());
        QVERIFY(engine.requestBchNativeObservation());QTRY_COMPARE(engine.bchNativeObservationStatus().value("state").toString(),QString("confirmed"));
    }
    void bchPublicationRepairRequiresReviewAndExcludesOtherOperations() {
        PublicationRepairFixture fixture;QVERIFY(fixture.createRepair());DexEngine engine;
        QVERIFY(engine.configureBchPublicationRepair(fixture.wrapper));
        QVERIFY(!engine.submitBchPublicationRepair(QString(64,'0')));QVERIFY(read(fixture.log).isEmpty());
        QVERIFY(engine.requestBchPublicationRepairReview("prepared"));
        QVERIFY(!engine.requestBchPublicationRepairReview("signed"));
        QVERIFY(!engine.requestBchNativeProofCheck());
        QTRY_COMPARE(engine.bchPublicationRepairStatus().value("state").toString(),QString("reviewed"));
        const auto approval=engine.bchPublicationRepairStatus().value("review").toMap().value("commitment").toString();
        QVERIFY(engine.submitBchPublicationRepair(approval));
        QVERIFY(!engine.submitBchPublicationRepair(approval));QVERIFY(!engine.requestBchNativeProofCheck());
        QTRY_COMPARE(engine.bchPublicationRepairStatus().value("state").toString(),QString("repaired"));
        QVERIFY(!engine.bchPublicationRepairStatus().value("chainObserved").toBool());
        QCOMPARE(read(fixture.log),QByteArray("review\nsubmit\n"));
        QVERIFY(engine.requestBchPublicationRepairReview("signed"));
        QTRY_COMPARE(engine.bchPublicationRepairStatus().value("state").toString(),QString("reviewed"));
        QVERIFY(!engine.submitBchPublicationRepair(approval));
        QCOMPARE(engine.bchPublicationRepairStatus().value("state").toString(),QString("unknown"));
    }
    void bchSuccessReleaseReviewRequiresSavedProofAndExplicitRequest() {
        Context fixture;QVERIFY(fixture.create());
        QVERIFY(save(fixture.config.value("quoteFile").toString(),QJsonDocument(fixture.record).toJson(QJsonDocument::Compact)));
        const QByteArray helper=R"PY(#!/usr/bin/python3
import json,pathlib,sys,time,hashlib
request=json.load(sys.stdin);root=pathlib.Path(__file__).parent
assert set(request)==({'schema','requestId','commitment'} if sys.argv[1]=='--success-preparation-stdio-v1' else {'schema','requestId'})
with (root/'calls').open('a') as f:f.write(sys.argv[1]+'\n')
c=json.loads((root/'config.json').read_text());terms=json.loads(pathlib.Path(c['quoteFile']).read_text())['terms']
context={'bchFundingOutpoint':'a'*64+':0','destination':'B'*95,'admission':'1'*64,'agreement':'4'*64}
details={'schema':'monzero-bch-native-proof-review-v1','action':'retain-native-payment-proof',
 'swapId':c['tradeId'],'quote':list(bytes.fromhex(c['quoteCommitment'])),'agreement':[68]*32,'admission':[17]*32,
 'bchFundingOutpoint':context['bchFundingOutpoint'],'genesis':terms['xmzGenesis'],'destination':context['destination'],
 'amountAtoms':terms['xmzAtoms'],'txid':'b'*64,'message':[2]*32,'signature':[3]*32}
compact=lambda v:json.dumps(v,sort_keys=True,separators=(',',':')).encode()
review={'details':details,'commitment':hashlib.sha256(b'monzero-bch-native-proof-review-v1\0'+compact(details)).hexdigest()}
base={'requestId':request['requestId'],'tradeId':c['tradeId'],'executable':False,'chainObserved':False}
time.sleep(0.05)
if sys.argv[1]=='--native-proof-context-stdio-v1':base.update(schema='monzero-bch-native-proof-context-response-v1',context=context)
elif sys.argv[1]=='--native-proof-status-stdio-v1':base.update(schema='monzero-bch-native-proof-status-response-v1',review=review,receipt={'state':'retained','receivedAt':str(c['admittedAt'])})
elif sys.argv[1] in ('--success-release-review-stdio-v1','--success-preparation-stdio-v1','--success-preparation-status-stdio-v1','--success-signature-review-stdio-v1','--success-signed-release-review-stdio-v1'):
 d={'schema':'monzero-bch-success-release-review-v1','action':'prepare-bch-success-release',
  'swapId':c['tradeId'],'quote':details['quote'],'agreement':details['agreement'],'admission':details['admission'],
  'nativeProof':[9]*32,'bchDeployment':[119]*32,'bchFundingOutpoint':details['bchFundingOutpoint'],
  'bchAtoms':terms['bchAtoms'],'bchPayoutScript':terms['bchPayoutScript'],
  'bchPayoutAtoms':str(int(terms['bchAtoms'])-int(terms['bchLockFeeAtoms'])),'bchFeeAtoms':terms['bchLockFeeAtoms'],
  'nativeTxid':details['txid'],'nativeDestination':details['destination'],'nativeAmountAtoms':details['amountAtoms'],
  'minimumBchConfirmations':int(terms['bchConfirmations']),'minimumNativeConfirmations':int(terms['xmzConfirmations']),
  'cancellationMarginBlocks':5}
 operation='signature' if sys.argv[1]=='--success-signature-review-stdio-v1' else 'signed-release' if sys.argv[1]=='--success-signed-release-review-stdio-v1' else 'release'
 if operation!='release':d['action']='retain-bch-success-signature' if operation=='signature' else 'release-signed-bch-success'
 base.update(schema=f'monzero-bch-success-{operation}-review-response-v1',review={'details':d,
  'commitment':hashlib.sha256(b'monzero-bch-success-release-review-v1\0'+compact(d)).hexdigest()})
 if sys.argv[1]=='--success-preparation-stdio-v1':
  assert request['commitment']==base['review']['commitment']
  (root/'prepared').write_text('prepared')
  base.update(schema='monzero-bch-success-preparation-response-v1',state='prepared',chainObserved=True)
 elif sys.argv[1]=='--success-preparation-status-stdio-v1':
  base.update(schema='monzero-bch-success-preparation-status-response-v1',preparation=
   {'state':'prepared','preparedAt':str(int(time.time())),'signatureRetained':False} if (root/'prepared').exists() else None)
elif sys.argv[1]=='--native-observation-stdio-v1':
 base.update(schema='monzero-bch-native-observation-response-v1',chainObserved=True,review=review,
  observation={'state':'confirmed','txid':details['txid'],'destination':details['destination'],
   'amountAtoms':details['amountAtoms'],'genesis':details['genesis'],'tip':'c'*64,'height':'8','tipHeight':'10',
   'confirmations':'3','observedAt':str(int(time.time()))})
else:sys.exit(1)
sys.stdout.buffer.write(compact(base))
)PY";
        QVERIFY(save(fixture.helper,helper,true));fixture.config["helperDigest"]=QString::fromLatin1(QCryptographicHash::hash(helper,QCryptographicHash::Sha256).toHex());QVERIFY(fixture.writeConfig());
        const auto proof=fixture.directory.filePath("proof.json"),observer=fixture.directory.filePath("observer.json");
        QVERIFY(save(proof,QJsonDocument(QJsonObject{{"schema","monzero-private-bch-native-proof-v1"},
            {"admissionConfigFile",fixture.path},{"peerMessageFile",fixture.directory.filePath("absent-peer")}}).toJson(QJsonDocument::Compact)));
        QVERIFY(save(observer,QJsonDocument(QJsonObject{{"schema","monzero-private-bch-native-observation-v1"},
            {"admissionConfigFile",fixture.path},{"nativeRpcFile",fixture.directory.filePath("absent-rpc")}}).toJson(QJsonDocument::Compact)));
        const auto release=fixture.directory.filePath("release.json");
        QVERIFY(save(release,QJsonDocument(QJsonObject{{"schema","monzero-private-bch-success-release-review-v1"},
            {"admissionConfigFile",fixture.path},{"deploymentCommitment",QString(64,'7')},{"safetyBlocks",5}}).toJson(QJsonDocument::Compact)));
        const auto preparation=fixture.directory.filePath("success-preparation.json");
        const auto bchRpc=fixture.directory.filePath("bch-rpc.json"),nativeRpc=fixture.directory.filePath("native-rpc.json");
        QVERIFY(save(bchRpc,"{}"));QVERIFY(save(nativeRpc,"{}"));
        QVERIFY(save(preparation,QJsonDocument(QJsonObject{{"schema","monzero-private-bch-success-preparation-v1"},
            {"admissionConfigFile",fixture.path},{"deploymentCommitment",QString(64,'7')},{"safetyBlocks",5},
            {"bchRpcFile",bchRpc},{"nativeRpcFile",nativeRpc}}).toJson(QJsonDocument::Compact)));
        DexEngine engine;QVERIFY(engine.configureBchNativeProof(proof));QVERIFY(engine.configureBchNativeObservation(observer));
        QVERIFY(engine.configureBchSuccessPreparation(preparation));QVERIFY(!engine.requestBchSuccessPreparationCheck());QVERIFY(!engine.submitBchSuccessPreparation(QString(64,'0')));
        QVERIFY(engine.configureBchSuccessReleaseReview(release));QVERIFY(!engine.requestBchSuccessReleaseReview());
        QVERIFY(engine.configureBchSuccessSignatureReview(release));QVERIFY(!engine.requestBchSuccessSignatureReview());
        QVERIFY(engine.configureBchSuccessSignedReleaseReview(release));QVERIFY(!engine.requestBchSuccessSignedReleaseReview());
        QSignalSpy signingChanges(&engine,&DexEngine::bchSuccessSignatureReviewChanged);
        QSignalSpy releaseChanges(&engine,&DexEngine::bchSuccessSignedReleaseReviewChanged);
        QVERIFY(!engine.requestBchNativeObservation());QVERIFY(!QFile::exists(fixture.log));
        engine.requestBchStartupChecks();QVERIFY(!engine.requestBchNativeObservation());
        QTRY_COMPARE(engine.bchNativeProofStatus().value("state").toString(),QString("saved"));
        QCOMPARE(read(fixture.log),QByteArray("--native-proof-context-stdio-v1\n--native-proof-status-stdio-v1\n"));
        QVERIFY(engine.requestBchSuccessPreparationCheck());QVERIFY(!engine.requestBchSuccessReleaseReview());
        QTRY_COMPARE(engine.bchSuccessPreparationStatus().value("state").toString(),QString("checked"));
        QVERIFY(engine.bchSuccessPreparationStatus().value("statusKnown").toBool());
        QVERIFY(!engine.bchSuccessPreparationStatus().value("attempted").toBool());
        QVERIFY(engine.requestBchSuccessReleaseReview());QVERIFY(!engine.requestBchNativeProofCheck());
        QVERIFY(!engine.requestBchNativeObservation());
        QTRY_COMPARE(engine.bchSuccessReleaseReviewStatus().value("state").toString(),QString("reviewed"));
        const auto commitment=engine.bchSuccessReleaseReviewStatus().value("review").toMap().value("commitment").toString();
        const auto calls=read(fixture.log);QVERIFY(!engine.submitBchSuccessPreparation(QString(64,'0')));QCOMPARE(read(fixture.log),calls);
        QVERIFY(engine.submitBchSuccessPreparation(commitment));QVERIFY(!engine.requestBchNativeProofCheck());
        QVERIFY(!engine.requestBchSuccessReleaseReview());QVERIFY(!engine.requestBchNativeObservation());
        QTRY_COMPARE(engine.bchSuccessPreparationStatus().value("state").toString(),QString("prepared"));
        QVERIFY(engine.bchSuccessPreparationStatus().value("attempted").toBool());
        QVERIFY(engine.requestBchSuccessSignatureReview());
        QVERIFY(!engine.requestBchSuccessSignedReleaseReview());QVERIFY(!engine.requestBchSuccessReleaseReview());
        QVERIFY(!engine.requestBchNativeProofCheck());QVERIFY(!engine.requestBchSuccessPreparationCheck());
        QVERIFY(!engine.bchSuccessSignedReleaseReviewStatus().value("reviewAvailable").toBool());
        QTRY_COMPARE(engine.bchSuccessSignatureReviewStatus().value("state").toString(),QString("reviewed"));
        const auto signingCommitment=engine.bchSuccessSignatureReviewStatus().value("review").toMap().value("commitment").toString();
        QVERIFY(signingCommitment!=commitment);
        QVERIFY(engine.requestBchSuccessSignedReleaseReview());QVERIFY(!engine.requestBchSuccessSignatureReview());
        QVERIFY(!engine.requestBchNativeObservation());QVERIFY(!engine.submitBchSuccessPreparation(commitment));
        QTRY_COMPARE(engine.bchSuccessSignedReleaseReviewStatus().value("state").toString(),QString("reviewed"));
        const auto signedCommitment=engine.bchSuccessSignedReleaseReviewStatus().value("review").toMap().value("commitment").toString();
        QVERIFY(signedCommitment!=commitment && signedCommitment!=signingCommitment);
        QVERIFY(!engine.bchSuccessSignedReleaseReviewStatus().value("chainObserved").toBool());
        QVERIFY(signingChanges.count()>0 && releaseChanges.count()>0);
        QVERIFY(engine.requestBchSuccessPreparationCheck());QVERIFY(!engine.requestBchNativeObservation());
        QVERIFY(engine.bchSuccessSignatureReviewStatus().value("review").toMap().isEmpty());
        QVERIFY(engine.bchSuccessSignedReleaseReviewStatus().value("review").toMap().isEmpty());
        QTRY_COMPARE(engine.bchSuccessPreparationStatus().value("state").toString(),QString("saved"));
        QVERIFY(!engine.bchSuccessPreparationStatus().value("chainObserved").toBool());
        QVERIFY(engine.requestBchNativeObservation());QVERIFY(!engine.requestBchNativeProofCheck());
        QVERIFY(!engine.requestBchSuccessReleaseReview());
        QTRY_COMPARE(engine.bchNativeObservationStatus().value("state").toString(),QString("confirmed"));
        QVERIFY(engine.bchNativeObservationStatus().value("chainObserved").toBool());
        QVERIFY(engine.requestBchSuccessSignatureReview());
        QTRY_COMPARE(engine.bchSuccessSignatureReviewStatus().value("state").toString(),QString("reviewed"));
        QVERIFY(engine.requestBchSuccessSignedReleaseReview());
        QTRY_COMPARE(engine.bchSuccessSignedReleaseReviewStatus().value("state").toString(),QString("reviewed"));
        QVERIFY(engine.requestBchNativeProofCheck());QVERIFY(!engine.bchNativeObservationStatus().value("chainObserved").toBool());
        QVERIFY(engine.bchSuccessSignatureReviewStatus().value("review").toMap().isEmpty());
        QVERIFY(engine.bchSuccessSignedReleaseReviewStatus().value("review").toMap().isEmpty());
        QVERIFY(engine.bchSuccessReleaseReviewStatus().value("review").toMap().isEmpty());
        QVERIFY(engine.bchSuccessPreparationStatus().value("review").toMap().isEmpty());
        QVERIFY(!engine.bchSuccessPreparationStatus().value("chainObserved").toBool());
        QVERIFY(!engine.submitBchSuccessPreparation(commitment));
        QTRY_COMPARE(engine.bchNativeProofStatus().value("state").toString(),QString("saved"));
        QVERIFY(engine.bchNativeObservationStatus().value("observation").toMap().isEmpty());
        QVERIFY(engine.requestBchNativeObservation());QTRY_COMPARE(engine.bchNativeObservationStatus().value("state").toString(),QString("confirmed"));
        QVERIFY(engine.requestBchSuccessReleaseReview());QTRY_COMPARE(engine.bchSuccessReleaseReviewStatus().value("state").toString(),QString("reviewed"));
        QVERIFY(QFile::remove(bchRpc));QVERIFY(QFile::remove(nativeRpc));
        QVERIFY(engine.requestBchSuccessPreparationCheck());
        QTRY_COMPARE(engine.bchSuccessPreparationStatus().value("state").toString(),QString("saved"));
        const auto restoredCalls=read(fixture.log);QVERIFY(!engine.submitBchSuccessPreparation(commitment));QCOMPARE(read(fixture.log),restoredCalls);
    }
    void bchPunishmentSubmissionRequiresFreshReview() {
        PunishmentWorkerContext c;QVERIFY(c.create());QVERIFY(c.submissionFiles());DexEngine engine;
        QVERIFY(!engine.configureBchPunishmentSubmission(c.submissionPath));QVERIFY(engine.configureBchPunishment(c.wrapper));
        QVERIFY(engine.configureBchPunishmentObservation(c.observationPath));QVERIFY(engine.configureBchPunishmentSubmission(c.submissionPath));
        engine.requestBchStartupChecks();QTRY_COMPARE(engine.bchPunishmentStatus().value("state").toString(),QString("checked"));
        QVERIFY(!engine.submitBchPunishment(QString(64,'0')));QVERIFY(engine.requestBchPunishmentReview());
        QTRY_COMPARE(engine.bchPunishmentStatus().value("state").toString(),QString("reviewed"));
        const auto approval=engine.bchPunishmentStatus().value("review").toMap().value("commitment").toString();
        QVERIFY(!engine.submitBchPunishment(QString(64,'0')));QVERIFY(engine.submitBchPunishment(approval));
        QVERIFY(!engine.submitBchPunishment(approval));QVERIFY(!engine.observeBchPunishment());
        QTRY_COMPARE(engine.bchPunishmentStatus().value("state").toString(),QString("acknowledged"));
        QVERIFY(!engine.submitBchPunishment(approval));QVERIFY(!engine.bchPunishmentStatus().value("chainObserved").toBool());
        QCOMPARE(read(c.log).count("--punish-submit-stdio-v1"),1);
    }
    void tradeKeyStoreEncryptsAndUnlocksTheTwoSecrets() {
        QTemporaryDir dir; QVERIFY(dir.isValid());
        const auto path=dir.filePath("trade-keys.json");
        DexTradeKeyStore store(path);
        QVERIFY(!store.exists());
        const auto made=store.create("a strong trading password");
        QVERIFY(made.ok); QVERIFY(store.exists());
        QCOMPARE(made.swapSeedHex.size(), 64); QCOMPARE(made.evmKeyHex.size(), 64);   // 32 bytes hex each
        QVERIFY(made.swapSeedHex!=made.evmKeyHex);
        static const QRegularExpression hex64("\\A[0-9a-f]{64}\\z");
        QVERIFY(hex64.match(made.swapSeedHex).hasMatch()); QVERIFY(hex64.match(made.evmKeyHex).hasMatch());
        // The file holds neither secret in the clear
        QFile f(path); QVERIFY(f.open(QIODevice::ReadOnly)); const auto raw=f.readAll(); f.close();
        QVERIFY(!raw.contains(made.swapSeedHex)); QVERIFY(!raw.contains(made.evmKeyHex));
        QVERIFY(!raw.contains(QByteArray::fromHex(made.swapSeedHex)));
        // The right password returns the same keys
        const auto opened=DexTradeKeyStore(path).unlock("a strong trading password");
        QVERIFY(opened.ok); QCOMPARE(opened.swapSeedHex, made.swapSeedHex); QCOMPARE(opened.evmKeyHex, made.evmKeyHex);
        // A wrong password fails
        QVERIFY(!DexTradeKeyStore(path).unlock("not the password").ok);
        // create() refuses to overwrite an existing store
        QVERIFY(!DexTradeKeyStore(path).create("another").ok);
        // A tampered ciphertext fails to open
        QVERIFY(f.open(QIODevice::ReadWrite)); auto doc=QJsonDocument::fromJson(f.readAll()).object();
        auto box=QByteArray::fromHex(doc.value("box").toString().toLatin1()); box[0]=box[0]^0x01;
        doc["box"]=QString::fromLatin1(box.toHex()); f.resize(0); f.write(QJsonDocument(doc).toJson()); f.close();
        QVERIFY(!DexTradeKeyStore(path).unlock("a strong trading password").ok);
    }
    void bchPunishmentObservationIsExplicit() {
        PunishmentWorkerContext c;QVERIFY(c.create());QVERIFY(c.observationFiles());DexEngine engine;
        QVERIFY(!engine.configureBchPunishmentObservation(c.observationPath));
        QVERIFY(engine.configureBchPunishment(c.wrapper));QVERIFY(engine.configureBchPunishmentObservation(c.observationPath));
        engine.requestBchStartupChecks();QTRY_COMPARE(engine.bchPunishmentStatus().value("state").toString(),QString("checked"));
        QCOMPARE(read(c.log),QByteArray("--punish-status-stdio-v1\n"));QVERIFY(!engine.bchPunishmentStatus().value("chainObserved").toBool());
        QVERIFY(engine.observeBchPunishment());QVERIFY(!engine.requestBchPunishmentCheck());
        QTRY_VERIFY(!engine.bchPunishmentStatus().value("busy").toBool());QVERIFY(engine.bchPunishmentStatus().value("chainObserved").toBool());
        QVERIFY(!engine.bchPunishmentStatus().value("submitAvailable").toBool());
    }
    void boundWalletServicePreservesTradeDirectory() {
        QTemporaryDir directory;QVERIFY(directory.isValid());
        QVERIFY(QFile::setPermissions(directory.path(),QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        const auto program=QCoreApplication::applicationFilePath();
        const auto digest=QString::fromLatin1(QCryptographicHash::hash(read(program),QCryptographicHash::Sha256).toHex());
        const QString trade="11111111-1111-4111-8111-111111111111",other="22222222-2222-4222-8222-222222222222";
        const auto binding=directory.filePath("service.binding"),state=directory.filePath("service.state");
        {
            SwapWalletRpcProcess first;QSignalSpy stopped(&first,&SwapWalletRpcProcess::stopped);
            QVERIFY(!first.startBoundWithDigest(program,digest,directory.path(),"invalid",1,6));
            QVERIFY(first.startBoundWithDigest(program,digest,directory.path(),trade,1,6));
            QTRY_VERIFY(first.walletOperationAvailable());
            QVERIFY(!LitecoinJournalProtocol::privateConfig(binding).isEmpty());
            QVERIFY(save(directory.filePath("wallets/retained-wallet"),"fixture-wallet"));
            SwapWalletRpcProcess concurrent;QVERIFY(!concurrent.startBoundWithDigest(program,digest,directory.path(),trade,1,6));
            QTRY_COMPARE(stopped.count(),1);QVERIFY(stopped.at(0).at(0).toBool());
        }
        const auto original=read(binding);
        {
            SwapWalletRpcProcess wrong,changed,unbound;
            QVERIFY(!wrong.startBoundWithDigest(program,digest,directory.path(),other,1,6));
            QVERIFY(!changed.startBoundWithDigest(program,digest,directory.path(),trade,1,7));
            QVERIFY(!unbound.resumeCleanWithDigest(program,digest,directory.path(),1,6));
            QCOMPARE(read(binding),original);
        }
        {
            SwapWalletRpcProcess resumed;QSignalSpy stopped(&resumed,&SwapWalletRpcProcess::stopped);
            QVERIFY(resumed.startBoundWithDigest(program,digest,directory.path(),trade,1,6));
            QTRY_VERIFY(resumed.walletOperationAvailable());
            QCOMPARE(resumed.dataDirectory(),directory.path());
            QCOMPARE(read(directory.filePath("wallets/retained-wallet")),QByteArray("fixture-wallet"));
            QVERIFY(!resumed.beginWalletOperation().isEmpty());
            QTRY_COMPARE(stopped.count(),1);QVERIFY(!stopped.at(0).at(0).toBool());
        }
        SwapWalletRpcProcess uncertain;QVERIFY(!uncertain.startBoundWithDigest(program,digest,directory.path(),trade,1,6));
        QCOMPARE(read(binding),original);QVERIFY(read(state).contains("recovery-required"));
        {
            // An upgraded or moved app brings another copy of the wallet RPC: after a clean stop the
            // folder moves to it; while a stop is uncertain it does not
            QTemporaryDir newer;QVERIFY(newer.isValid());
            const auto copy=newer.filePath("monzero-wallet-rpc");
            QVERIFY(QFile::copy(program,copy));
            QVERIFY(QFile::setPermissions(copy,QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
            SwapWalletRpcProcess notYet;QVERIFY(!notYet.startBoundWithDigest(copy,digest,directory.path(),trade,1,6));
            QCOMPARE(read(binding),original);
            const auto uncertainState=read(state);
            QVERIFY(save(state,"monzero-swap-rpc-v1\nstopped\n"));
            SwapWalletRpcProcess otherPort;QVERIFY(!otherPort.startBoundWithDigest(copy,digest,directory.path(),trade,1,7));
            QCOMPARE(read(binding),original);
            {
                SwapWalletRpcProcess upgraded;QSignalSpy stopped(&upgraded,&SwapWalletRpcProcess::stopped);
                QVERIFY(upgraded.startBoundWithDigest(copy,digest,directory.path(),trade,1,6));
                QTRY_VERIFY(upgraded.walletOperationAvailable());
                QVERIFY(read(binding).contains(QFile::encodeName(copy)));
                QCOMPARE(read(directory.filePath("wallets/retained-wallet")),QByteArray("fixture-wallet"));
                QTRY_COMPARE(stopped.count(),1);
            }
            // Back to the first program for the checks below (clean stop again)
            SwapWalletRpcProcess back;QSignalSpy backStopped(&back,&SwapWalletRpcProcess::stopped);
            QVERIFY(back.startBoundWithDigest(program,digest,directory.path(),trade,1,6));
            QTRY_COMPARE(backStopped.count(),1);
            QCOMPARE(read(binding),original);
            QVERIFY(save(state,uncertainState));
        }
        for (const auto &interrupted:{QByteArray("active"),QByteArray("operation-pending"),QByteArray("invalid")}) {
            QVERIFY(save(state,"monzero-swap-rpc-v1\n"+interrupted+"\n"));
            SwapWalletRpcProcess blocked;QVERIFY(!blocked.startBoundWithDigest(program,digest,directory.path(),trade,1,6));
            QCOMPARE(read(directory.filePath("wallets/retained-wallet")),QByteArray("fixture-wallet"));
        }
        QVERIFY(QFile::remove(state));
        SwapWalletRpcProcess partial;QVERIFY(!partial.startBoundWithDigest(program,digest,directory.path(),trade,1,6));
        QVERIFY(save(state,"monzero-swap-rpc-v1\nstopped\n"));QVERIFY(save(binding,original+" "));
        SwapWalletRpcProcess damaged;QVERIFY(!damaged.startBoundWithDigest(program,digest,directory.path(),trade,1,6));
        QCOMPARE(read(binding),original+" ");
        QTemporaryDir occupied;QVERIFY(occupied.isValid());
        QVERIFY(save(occupied.filePath("existing-wallet"),"retained"));
        SwapWalletRpcProcess fresh;QVERIFY(!fresh.startBoundWithDigest(program,digest,occupied.path(),trade,1,6));
        QVERIFY(!QFileInfo::exists(occupied.filePath("service.binding")));
        QCOMPARE(read(occupied.filePath("existing-wallet")),QByteArray("retained"));
    }
    void bchRefundWalletServiceCoordinator() {
        RefundWalletWorkerContext c;QVERIFY(c.create());
        const auto trade=c.config.value("tradeId").toString();QVERIFY(!QUuid(trade).isNull());
        const auto program=QCoreApplication::applicationFilePath();
        const auto digest=QString::fromLatin1(QCryptographicHash::hash(read(program),QCryptographicHash::Sha256).toHex());
        auto write=[&](const QString &path,QJsonObject value){return save(path,QJsonDocument(value).toJson(QJsonDocument::Compact));};
        const auto bch=c.directory.filePath("bch.json"),observer=c.directory.filePath("observer.json");
        QVERIFY(write(bch,{{"schema","monzero-private-bch-observer-rpc-v1"},{"port",18443},{"cookieFile",bch+".cookie"},{"checkpointHeight",1},{"checkpoint",QString(64,'7')},{"subversion","/Bitcoin Cash Node:29.0.0/"}}));
        QVERIFY(write(observer,{{"schema","monzero-private-bch-native-rpc-v1"},{"daemonPort",1},{"walletPort",7},{"loginFile",observer+".login"}}));
        const auto directory=c.directory.filePath("refund-service"),config=c.directory.filePath("refund-service.json");
        auto service=[&](const QJsonObject &changes){
            QJsonObject value{{"schema","monzero-private-bch-refund-wallet-service-v1"},{"tradeId",trade},{"program",program},
                {"programSha256",digest},{"directory",directory},{"daemonPort",1},{"walletPort",6},{"bchRpcFile",bch},{"observerRpcFile",observer}};
            for (auto it=changes.begin();it!=changes.end();++it) value[it.key()]=it.value();
            return write(config,value);
        };
        auto state=[](DexEngine &engine){return engine.bchRefundWalletStatus().value("serviceState").toString();};
        {
            DexEngine engine;QVERIFY(service({}));
            QVERIFY(!engine.configureBchRefundWalletService(config)); // no status configuration yet
            QVERIFY(engine.configureBchRefundWallet(c.wrapper));
            QCOMPARE(state(engine),QString("unconfigured"));
            for (const auto &bad:{QJsonObject{{"tradeId","22222222-2222-4222-8222-222222222222"}},QJsonObject{{"walletPort",1}},
                QJsonObject{{"programSha256","x"}},QJsonObject{{"directory","relative"}},QJsonObject{{"observerRpcFile",bch}},
                QJsonObject{{"directory",directory+"/"}},QJsonObject{{"extra",true}}}) {
                QVERIFY(service(bad));QVERIFY(!engine.configureBchRefundWalletService(config));
            }
            QVERIFY(!QFileInfo::exists(directory));
            QVERIFY(service({}));QVERIFY(engine.configureBchRefundWalletService(config));
            QVERIFY(!engine.configureBchRefundWalletService(config));
            QTRY_COMPARE(state(engine),QString("attached"));
            QVERIFY(engine.bchRefundWalletStatus().value("serviceOwned").toBool());
            QVERIFY(engine.bchRefundWalletStatus().value("reviewConfigured").toBool());
            QVERIFY(!QFileInfo::exists(c.log)); // provisioning starts no helper
            QVERIFY(save(QDir(directory).filePath("wallets/retained-wallet"),"fixture-wallet"));
            QTRY_COMPARE(state(engine),QString("stopped")); // fixture service exits cleanly
            QVERIFY(!engine.bchRefundWalletStatus().value("serviceOwned").toBool());
        }
        const auto binding=read(QDir(directory).filePath("service.binding"));QVERIFY(binding.contains(trade.toLatin1()));
        {
            DexEngine engine;QVERIFY(engine.configureBchRefundWallet(c.wrapper));
            QVERIFY(engine.configureBchRefundWalletService(config));
            QTRY_COMPARE(state(engine),QString("attached"));
            QCOMPARE(read(QDir(directory).filePath("wallets/retained-wallet")),QByteArray("fixture-wallet"));
            engine.shutdownBchRefundWalletService(); // returns once the service has stopped
            QVERIFY(state(engine)=="stopped" || state(engine)=="recovery-required");
        }
        QCOMPARE(read(QDir(directory).filePath("service.binding")),binding);
        for (const auto &interrupted:{QByteArray("recovery-required"),QByteArray("operation-pending"),QByteArray("active")}) {
            const auto bytes="monzero-swap-rpc-v1\n"+interrupted+"\n";
            QVERIFY(save(QDir(directory).filePath("service.state"),bytes));
            DexEngine engine;QVERIFY(engine.configureBchRefundWallet(c.wrapper));
            QVERIFY(engine.configureBchRefundWalletService(config));
            QCOMPARE(state(engine),QString("start-refused"));
            QVERIFY(!engine.bchRefundWalletStatus().value("reviewConfigured").toBool());
            QTest::qWait(300);QCOMPARE(state(engine),QString("start-refused"));
            QCOMPARE(read(QDir(directory).filePath("service.state")),bytes);
            QCOMPARE(read(QDir(directory).filePath("wallets/retained-wallet")),QByteArray("fixture-wallet"));
        }
    }
    void bchRefundWalletProvisionedConfigLifetime() {
        RefundWalletWorkerContext c;QVERIFY(c.create());SwapWalletRpcProcess owner;
        QVERIFY(owner.startFresh(QCoreApplication::applicationFilePath(),c.directory.path(),1,6));
        QString native;QTRY_VERIFY(!(native=owner.provisionBchNativeSession()).isEmpty());
        const auto bch=c.directory.filePath("bch.json"),observer=c.directory.filePath("observer.json");
        auto write=[&](const QString &path,QJsonObject value){return save(path,QJsonDocument(value).toJson(QJsonDocument::Compact));};
        QVERIFY(write(bch,{{"schema","monzero-private-bch-observer-rpc-v1"},{"port",18443},{"cookieFile",bch+".cookie"},{"checkpointHeight",1},{"checkpoint",QString(64,'7')},{"subversion","/Bitcoin Cash Node:29.0.0/"}}));
        QVERIFY(write(observer,{{"schema","monzero-private-bch-native-rpc-v1"},{"daemonPort",1},{"walletPort",7},{"loginFile",observer+".login"}}));
        QString generated;
        {
            BchRefundWalletJob job;QVERIFY(job.configure(c.wrapper));
            QVERIFY(job.provisionOwnedReview(&owner,bch,observer));
            auto files=QDir(owner.dataDirectory()).entryList({"bch-refund-wallet-review-*"},QDir::Files);QCOMPARE(files.size(),1);
            generated=QDir(owner.dataDirectory()).filePath(files.first());
            QVERIFY(!LitecoinJournalProtocol::privateConfig(generated).isEmpty());
            QVERIFY(!job.status().value("busy").toBool());QVERIFY(!QFileInfo::exists(c.log));
            job.discardProvisionedReview();QVERIFY(!QFileInfo::exists(generated));
            QVERIFY(!job.status().value("reviewConfigured").toBool());
            QVERIFY(job.provisionOwnedReview(&owner,bch,observer));
            files=QDir(owner.dataDirectory()).entryList({"bch-refund-wallet-review-*"},QDir::Files);QCOMPARE(files.size(),1);
            generated=QDir(owner.dataDirectory()).filePath(files.first());
        }
        QVERIFY(!QFileInfo::exists(generated));QVERIFY(owner.ownsBchNativeSession(native));
    }
    void bchRefundWalletOwnedSubmission() {
        for (const bool lost:{false,true}) {
            RefundWalletWorkerContext c;QVERIFY(c.create());
            auto policy=c.config.value("policy").toObject();policy["xmz_confirmations"]=1;c.config["policy"]=policy;
            auto details=refundWalletStatusValue(c);details.remove("chainObserved");details.remove("executable");
            details["refund"]=details.take("refundHint");details["schema"]="monzero-bch-native-refund-wallet-review-v1";
            details["action"]="restore";details["restoreHeight"]=0;details["minimumBchConfirmations"]=2;details["minimumXmzConfirmations"]=1;
            details["walletBackend"]=QJsonObject{{"schema","monzero-local-wallet-endpoint-v1"},{"host","127.0.0.1"},{"daemonPort",1},{"walletPort",6}};
            QByteArray bytes="monzero-bch-native-refund-wallet-review-v1";bytes.append('\0');bytes+=QJsonDocument(details).toJson(QJsonDocument::Compact);
            const auto commitment=QString::fromLatin1(QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex());
            const QJsonObject review{{"details",details},{"commitment",commitment}};
            const QByteArray program=R"PY(#!/usr/bin/python3
import json,sys,pathlib,time
config_path=pathlib.Path(sys.argv[2]);r=json.load(sys.stdin)
config=json.loads(config_path.read_text())
root=pathlib.Path(config.get('statusConfigFile',str(config_path))).parent
kind=sys.argv[1].split('-wallet-')[1].split('-stdio-')[0]
with (root/'controller-calls').open('a') as log:log.write(kind+'\n')
wallet=json.loads((root/'status.json').read_text())
if kind=='status':v=dict(schema='monzero-bch-native-refund-wallet-status-response-v1',requestId=r['requestId'],tradeId=wallet['swapId'],executable=False,chainObserved=False,wallet=wallet)
elif kind=='review':v=dict(schema='monzero-bch-native-refund-wallet-review-response-v1',requestId=r['requestId'],tradeId=wallet['swapId'],executable=False,chainObserved=True,observedAt=int(time.time()),review=json.loads((root/'controller-review').read_text()))
else:
 assert kind=='submit' and r['password']=='fixture' and r['action']=='restore'
 assert r['commitment']==json.loads((root/'controller-review').read_text())['commitment']
 if (root/'mode').read_text()=='lost':sys.exit(1)
 wallet['state']='ready';wallet['walletIntent']=[2]*32
 v=dict(schema='monzero-bch-native-refund-wallet-submit-response-v1',requestId=r['requestId'],tradeId=wallet['swapId'],action='restore',approvedCommitment=r['commitment'],wallet=wallet,executable=False,chainObserved=False)
print(json.dumps(v,sort_keys=True,separators=(',',':')),end='')
)PY";
            QVERIFY(save(c.helper,program,true));c.config["helperDigest"]=QString::fromLatin1(QCryptographicHash::hash(program,QCryptographicHash::Sha256).toHex());QVERIFY(c.writeConfig());
            QVERIFY(save(c.mode,lost?QByteArray("lost"):QByteArray("success")));
            QVERIFY(save(c.directory.filePath("controller-review"),QJsonDocument(review).toJson(QJsonDocument::Compact)));
            SwapWalletRpcProcess owner,unrelated;DexEngine engine;
            QSignalSpy stopped(&owner,&SwapWalletRpcProcess::stopped),changed(&engine,&DexEngine::bchRefundWalletChanged);
            QVERIFY(!engine.attachBchRefundWalletService(&owner));QVERIFY(!engine.attachBchRefundWalletService(nullptr));
            QVERIFY(owner.startFresh(QCoreApplication::applicationFilePath(),c.directory.path(),1,6));
            QString native;QTRY_VERIFY(!(native=owner.provisionBchNativeSession()).isEmpty());
            auto write=[&](const QString &path,QJsonObject value){return save(path,QJsonDocument(value).toJson(QJsonDocument::Compact));};
            const auto bch=c.directory.filePath("bch.json"),observer=c.directory.filePath("observer.json"),wrapper=c.directory.filePath("controller-config.json");
            QVERIFY(write(bch,{{"schema","monzero-private-bch-observer-rpc-v1"},{"port",18443},{"cookieFile",bch+".cookie"},{"checkpointHeight",1},{"checkpoint",QString(64,'7')},{"subversion","/Bitcoin Cash Node:29.0.0/"}}));
            QVERIFY(write(observer,{{"schema","monzero-private-bch-native-rpc-v1"},{"daemonPort",1},{"walletPort",7},{"loginFile",observer+".login"}}));
            QVERIFY(write(wrapper,{{"schema","monzero-private-bch-native-refund-wallet-review-v1"},{"statusConfigFile",c.wrapper},{"bchRpcFile",bch},{"nativeRpcFile",native},{"observerRpcFile",observer}}));
            QVERIFY(engine.configureBchRefundWallet(c.wrapper));
            if (lost) {
                QVERIFY(engine.configureBchRefundWalletReview(wrapper));
                QVERIFY(!engine.attachBchRefundWalletService(&unrelated));QVERIFY(engine.attachBchRefundWalletService(&owner));
            } else {
                QVERIFY(!engine.provisionBchRefundWalletService(nullptr,bch,observer));
                QVERIFY(!engine.provisionBchRefundWalletService(&unrelated,bch,observer));
                QVERIFY(!engine.provisionBchRefundWalletService(&owner,bch,native));
                QCOMPARE(QDir(owner.dataDirectory()).entryList({"bch-refund-wallet-review-*"},QDir::Files).size(),0);
                QVERIFY(engine.provisionBchRefundWalletService(&owner,bch,observer));
                const auto files=QDir(owner.dataDirectory()).entryList({"bch-refund-wallet-review-*"},QDir::Files);
                QCOMPARE(files.size(),1);
                const auto generated=QDir(owner.dataDirectory()).filePath(files.first());
                QCOMPARE(read(generated),read(wrapper));
                QVERIFY(!engine.provisionBchRefundWalletService(&owner,bch,observer));
                QCOMPARE(QDir(owner.dataDirectory()).entryList({"bch-refund-wallet-review-*"},QDir::Files).size(),1);
            }
            QVERIFY(!engine.attachBchRefundWalletService(&owner));QVERIFY(engine.bchRefundWalletStatus().value("serviceOwned").toBool());
            QVERIFY(!engine.bchRefundWalletStatus().value("submitAvailable").toBool());
            engine.requestBchStartupChecks();QTRY_VERIFY(engine.bchRefundWalletStatus().value("reviewAvailable").toBool());
            QCOMPARE(read(c.directory.filePath("controller-calls")),QByteArray("status\n"));
            QVERIFY(engine.requestBchRefundWalletReview("restore"));QTRY_VERIFY(engine.bchRefundWalletStatus().value("submitAvailable").toBool());
            const auto count=changed.count();const auto held=owner.beginWalletOperation();QVERIFY(!held.isEmpty());
            QTRY_VERIFY(changed.count()>count);QVERIFY(!engine.bchRefundWalletStatus().value("submitAvailable").toBool());
            QByteArray secret("fixture");QVERIFY(!engine.submitBchRefundWallet(commitment,std::move(secret)));QVERIFY(secret.isEmpty());
            QVERIFY(owner.completeWalletOperation(held,true));QVERIFY(engine.bchRefundWalletStatus().value("submitAvailable").toBool());
            QVERIFY(!engine.submitBchRefundWallet(QString(64,'0'),"fixture"));
            QVERIFY(!engine.approveBchRefundWallet(commitment,"fixture","fixture",false));
            QVERIFY(!engine.approveBchRefundWallet(commitment,"fixture","wrong",true));
            QVERIFY(!engine.approveBchRefundWallet(QString(64,'0'),"fixture","fixture",true));
            QVERIFY(engine.approveBchRefundWallet(commitment,"fixture","fixture",true));
            QVERIFY(!engine.requestBchRefundWalletCheck());QVERIFY(!engine.requestBchRefundWalletReview("restore"));
            QVERIFY(!engine.submitBchRefundWallet(commitment,"fixture"));
            QTRY_VERIFY(!engine.bchRefundWalletStatus().value("busy").toBool());
            QCOMPARE(engine.bchRefundWalletStatus().value("state").toString(),lost?QString("recovery-required"):QString("ready"));
            QCOMPARE(engine.bchRefundWalletStatus().value("submissionUncertain").toBool(),lost);
            QVERIFY(!engine.bchRefundWalletStatus().value("submitAvailable").toBool());
            QCOMPARE(read(c.directory.filePath("controller-calls")),QByteArray("status\nreview\nsubmit\n"));
            QTRY_COMPARE(stopped.count(),1);QCOMPARE(stopped.at(0).at(0).toBool(),!lost);
            QVERIFY(!engine.bchRefundWalletStatus().value("serviceOwned").toBool());
        }
    }
    void bchRefundWalletReviewDispatchGuard() {
        RefundWalletWorkerContext fixture;QVERIFY(fixture.create());PunishmentWorkerContext other;QVERIFY(other.create());
        auto write=[&](QString path,QJsonObject value){return save(path,QJsonDocument(value).toJson(QJsonDocument::Compact));};
        const auto native=fixture.directory.filePath("native.json"),bch=fixture.directory.filePath("bch.json"),wrapper=fixture.directory.filePath("review.json");
        QVERIFY(write(native,{{"schema","monzero-private-bch-native-rpc-v1"},{"daemonPort",18081},{"walletPort",18083},{"loginFile",fixture.directory.filePath("never-read-login")}}));
        QVERIFY(write(bch,{{"schema","monzero-private-bch-observer-rpc-v1"},{"port",18443},{"cookieFile",bch+".cookie"},{"checkpointHeight",1},{"checkpoint",QString(64,'7')},{"subversion","/Bitcoin Cash Node:29.0.0/"}}));
        const auto observer=fixture.directory.filePath("observer.json");
        QVERIFY(write(observer,{{"schema","monzero-private-bch-native-rpc-v1"},{"daemonPort",18081},{"walletPort",18084},{"loginFile",fixture.directory.filePath("observer-login")}}));
        QVERIFY(write(wrapper,{{"schema","monzero-private-bch-native-refund-wallet-review-v1"},{"statusConfigFile",fixture.wrapper},{"bchRpcFile",bch},{"nativeRpcFile",native},{"observerRpcFile",observer}}));
        DexEngine engine;QVERIFY(!engine.configureBchRefundWalletReview(wrapper));QVERIFY(!engine.requestBchRefundWalletReview("restore"));
        QVERIFY(engine.configureBchRefundWallet(fixture.wrapper));QVERIFY(engine.configureBchRefundWalletReview(wrapper));
        QVERIFY(engine.configureBchPunishment(other.wrapper));engine.requestBchStartupChecks();
        QTRY_VERIFY(engine.bchRefundWalletStatus().value("reviewAvailable").toBool());
        QTRY_COMPARE(engine.bchRefundWalletStatus().value("state").toString(),QString("not-attempted"));
        QCOMPARE(read(fixture.log),QByteArray("--native-refund-wallet-status-stdio-v1\n"));
        QVERIFY(!engine.requestBchRefundWalletReview("send"));
        QVERIFY(engine.requestBchPunishmentCheck());QVERIFY(!engine.requestBchRefundWalletReview("restore"));
        QVERIFY(!engine.bchRefundWalletStatus().value("reviewAvailable").toBool());
        QTRY_VERIFY(!engine.bchPunishmentStatus().value("busy").toBool());
        QVERIFY(engine.requestBchRefundWalletReview("restore"));QVERIFY(!engine.requestBchPunishmentCheck());
        // Status-only synthetic helper intentionally rejects the review command.
        QTRY_COMPARE(engine.bchRefundWalletStatus().value("state").toString(),QString("unknown"));
        QVERIFY(engine.bchRefundWalletStatus().value("review").toMap().isEmpty());
        QVERIFY(!engine.bchRefundWalletStatus().value("chainObserved").toBool());
    }
    void bchRefundWalletStatusStartupAndGuard() {
        RefundWalletWorkerContext fixture;QVERIFY(fixture.create());PunishmentWorkerContext other;QVERIFY(other.create());
        DexEngine engine;QVERIFY(!engine.requestBchRefundWalletCheck());
        QVERIFY(engine.configureBchRefundWallet(fixture.wrapper));QVERIFY(engine.configureBchPunishment(other.wrapper));
        QVERIFY(engine.requestBchRefundWalletCheck());QVERIFY(!engine.requestBchPunishmentCheck());
        QVERIFY(!engine.requestBchRefundWalletCheck());QVERIFY(!engine.bchPunishmentStatus().value("checkAvailable").toBool());
        QTRY_COMPARE(engine.bchRefundWalletStatus().value("state").toString(),QString("not-attempted"));
        QVERIFY(engine.requestBchPunishmentCheck());QVERIFY(!engine.requestBchRefundWalletCheck());
        QVERIFY(!engine.bchRefundWalletStatus().value("checkAvailable").toBool());
        QTRY_VERIFY(!engine.bchPunishmentStatus().value("busy").toBool());
        QVERIFY(engine.bchRefundWalletStatus().value("checkAvailable").toBool());
        RefundWalletWorkerContext startup;QVERIFY(startup.create());DexEngine reopened;
        QVERIFY(reopened.configureBchRefundWallet(startup.wrapper));reopened.requestBchStartupChecks();
        QTRY_COMPARE(reopened.bchRefundWalletStatus().value("state").toString(),QString("not-attempted"));
        QCOMPARE(read(startup.log),QByteArray("--native-refund-wallet-status-stdio-v1\n"));
        QVERIFY(!reopened.bchRefundWalletStatus().value("chainObserved").toBool());
        QVERIFY(!reopened.bchRefundWalletStatus().value("executable").toBool());
    }
    void bchPunishmentStartupAndOperationGuard() {
        PunishmentWorkerContext fixture;QVERIFY(fixture.create());DexEngine engine;
        QVERIFY(!engine.requestBchPunishmentReview());QVERIFY(engine.configureBchPunishment(fixture.wrapper));
        QVERIFY(engine.configureBchAdmission(fixture.path));
        QVERIFY(engine.requestBchPunishmentReview());
        QVERIFY(!engine.requestBchAdmissionCheck());
        QVERIFY(!engine.requestBchPunishmentCheck());
        QTRY_VERIFY(!engine.bchPunishmentStatus().value("busy").toBool());
        QCOMPARE(engine.bchPunishmentStatus().value("state").toString(),QString("reviewed"));
        QVERIFY(!engine.bchPunishmentStatus().value("submitAvailable").toBool());
        QVERIFY(engine.requestBchAdmissionCheck());
        QVERIFY(!engine.requestBchPunishmentCheck());
        QTRY_VERIFY(!engine.bchAdmissionStatus().value("busy").toBool());
        QVERIFY(engine.requestBchPunishmentCheck());QTRY_VERIFY(!engine.bchPunishmentStatus().value("busy").toBool());
        QCOMPARE(engine.bchPunishmentStatus().value("state").toString(),QString("checked"));
        PunishmentWorkerContext startup;QVERIFY(startup.create());DexEngine reopened;
        QVERIFY(reopened.configureBchPunishment(startup.wrapper));reopened.requestBchStartupChecks();
        QTRY_COMPARE(reopened.bchPunishmentStatus().value("state").toString(),QString("checked"));
        QCOMPARE(read(startup.log),QByteArray("--punish-status-stdio-v1\n"));
    }
    void bchStartupChecksSerializeAndNeverPrepare() {
        Fixture fixture;QVERIFY(fixture.create());
        const QByteArray helper=R"PY(#!/usr/bin/python3
import pathlib,sys,json,time
request=json.load(sys.stdin)
assert set(request)=={'schema','requestId'}
root=pathlib.Path(__file__).parent
try:(root/'inflight').open('x').close()
except FileExistsError:
 (root/'overlap').write_text('overlap');sys.exit(1)
with (root/'calls').open('a') as f:f.write(sys.argv[1]+'\n')
time.sleep(0.05)
(root/'inflight').unlink()
if sys.argv[1]=='--native-proof-context-stdio-v1':
 c=json.loads((root/'config.json').read_text())
 context={'bchFundingOutpoint':'a'*64+':0','destination':'B'*95,'admission':'1'*64,'agreement':'4'*64}
 response={'schema':'monzero-bch-native-proof-context-response-v1','requestId':request['requestId'],
  'tradeId':c['tradeId'],'executable':False,'chainObserved':False,'context':context}
 sys.stdout.write(json.dumps(response,sort_keys=True,separators=(',',':')));sys.exit(0)
sys.exit(1)
)PY";
        QVERIFY(save(fixture.helper,helper,true));fixture.config["role"]="bch-funder";
        fixture.config["helperDigest"]=QString::fromLatin1(QCryptographicHash::hash(helper,QCryptographicHash::Sha256).toHex());
        QVERIFY(fixture.writeConfig());
        const auto funding=fixture.directory.filePath("funding.json"),preparation=fixture.directory.filePath("preparation.json");
        QVERIFY(save(funding,QJsonDocument(QJsonObject{{"schema","monzero-private-bch-funding-v1"},
            {"admissionConfigFile",fixture.path},{"deploymentCommitment",QString(64,'5')}}).toJson(QJsonDocument::Compact)));
        const QJsonObject policy{{"change_address","bchreg:qchange"},{"change_script","76a914"+QString(40,'3')+"88ac"},
            {"fee_rate_atoms_per_kb",1},{"maximum_fee",1},{"minimum_change",1},{"minimum_confirmations",3}};
        QVERIFY(save(preparation,QJsonDocument(QJsonObject{{"schema","monzero-private-bch-preparation-v1"},
            {"fundingConfigFile",funding},{"rpcFile",fixture.directory.filePath("absent")},{"policy",policy}}).toJson(QJsonDocument::Compact)));
        const auto recovery=fixture.directory.filePath("recovery.json");
        QVERIFY(save(recovery,QJsonDocument(QJsonObject{{"schema","monzero-private-bch-signing-recovery-v1"},
            {"preparationConfigFile",preparation},{"recoveredTransactionFile",fixture.directory.filePath("candidate-absent")}}).toJson(QJsonDocument::Compact)));
        const auto nativeAdmission=fixture.directory.filePath("native-admission.json"),receipt=fixture.directory.filePath("receipt.json");
        auto nativeConfig=fixture.config;nativeConfig["role"]="native-funder";
        QVERIFY(save(nativeAdmission,QJsonDocument(nativeConfig).toJson(QJsonDocument::Compact)));
        QVERIFY(save(receipt,QJsonDocument(QJsonObject{{"schema","monzero-private-bch-funding-receipt-v1"},
            {"admissionConfigFile",nativeAdmission},{"peerMessageFile",fixture.directory.filePath("absent-peer.json")}}).toJson(QJsonDocument::Compact)));
        const auto nativePreparation=fixture.directory.filePath("native-preparation.json");
        QVERIFY(save(nativePreparation,QJsonDocument(QJsonObject{{"schema","monzero-private-bch-native-preparation-v1"},
            {"admissionConfigFile",nativeAdmission},{"bchRpcFile",fixture.directory.filePath("absent-bch.json")},
            {"nativeRpcFile",fixture.directory.filePath("absent-native.json")},{"deploymentCommitment",QString(64,'7')},
            {"wallet",QString(95,'A')},{"account",0},{"priority",1},{"safetyBlocks",1}}).toJson(QJsonDocument::Compact)));
        DexEngine engine;QVERIFY(engine.configureBchAdmission(fixture.path));QVERIFY(engine.configureBchPreparation(preparation));
        QVERIFY(engine.configureBchFundingReceipt(receipt));
        QVERIFY(engine.configureBchNativePreparation(nativePreparation));
        QVERIFY(engine.configureBchNativeRelay(nativePreparation));
        const auto proof=fixture.directory.filePath("proof.json");
        QVERIFY(save(proof,QJsonDocument(QJsonObject{{"schema","monzero-private-bch-native-proof-v1"},
            {"admissionConfigFile",fixture.path},{"peerMessageFile",fixture.directory.filePath("absent-proof.json")}}).toJson(QJsonDocument::Compact)));
        QVERIFY(engine.configureBchNativeProof(proof));
        QVERIFY(engine.configureBchSigningRecovery(recovery));
        QVERIFY(engine.configureBchFunding(funding));QVERIFY(!QFile::exists(fixture.log));engine.requestBchStartupChecks();
        QVERIFY(engine.bchAdmissionStatus().value("busy").toBool());QVERIFY(!engine.prepareBchFunding());
        QVERIFY(!engine.requestBchFundingReceiptCheck());QVERIFY(!engine.requestBchFundingReceiptReview());
        QVERIFY(!engine.submitBchFundingReceipt(QString(64,'1')));
        QVERIFY(!engine.requestBchNativePreparationCheck());QVERIFY(!engine.requestBchNativePreparationReview());
        QVERIFY(!engine.submitBchNativePreparation(QString(64,'1')));
        QVERIFY(!engine.requestBchNativeRelayCheck());QVERIFY(!engine.requestBchNativeRelayReview());
        QVERIFY(!engine.submitBchNativeRelay(QString(64,'1')));
        QVERIFY(!engine.requestBchNativeProofCheck());QVERIFY(!engine.requestBchNativeProofReview());
        QVERIFY(!engine.submitBchNativeProof(QString(64,'1')));
        QVERIFY(!engine.requestBchFundingCheck());QVERIFY(!engine.requestBchLockReview());
        QVERIFY(!engine.requestBchLockCheck());QVERIFY(!engine.submitBchLock(QString(64,'1')));
        QVERIFY(!engine.requestBchSigningReview());QVERIFY(!engine.requestBchSigningCheck());QVERIFY(!engine.submitBchSigning(QString(64,'1')));
        QVERIFY(!engine.requestBchSigningRecoveryReview());QVERIFY(!engine.importBchSigningRecovery(QString(64,'1')));
        QTRY_COMPARE_WITH_TIMEOUT(read(fixture.log).count('\n'),10,10000);
        QTRY_VERIFY_WITH_TIMEOUT(!engine.bchFundingStatus().value("busy").toBool(),10000);
        QCOMPARE(read(fixture.log),QByteArray("--admission-status-stdio-v1\n--funding-receipt-status-stdio-v1\n--native-preparation-status-stdio-v1\n--native-relay-status-stdio-v1\n--native-proof-context-stdio-v1\n--native-proof-status-stdio-v1\n--funding-preparation-status-stdio-v1\n--funding-lock-status-stdio-v1\n--funding-signing-status-stdio-v1\n--funding-status-stdio-v1\n"));
        QCOMPARE(engine.bchPreparationStatus().value("state").toString(),QString("unknown"));
        QVERIFY(engine.bchPreparationStatus().value("result").toMap().isEmpty());
        QCOMPARE(engine.bchFundingReceiptStatus().value("state").toString(),QString("unknown"));
        QVERIFY(engine.bchFundingReceiptStatus().value("review").toMap().isEmpty());
        QCOMPARE(engine.bchNativePreparationStatus().value("state").toString(),QString("unknown"));
        QVERIFY(engine.bchNativePreparationStatus().value("review").toMap().isEmpty());
        QCOMPARE(engine.bchNativeProofStatus().value("state").toString(),QString("unknown"));
        QVERIFY(engine.requestBchNativeProofCheck());
        QVERIFY(!engine.requestBchNativeRelayCheck());QVERIFY(!engine.requestBchFundingCheck());
        QVERIFY(!engine.bchNativeRelayStatus().value("checkAvailable").toBool());
        QTRY_VERIFY(!engine.bchNativeProofStatus().value("busy").toBool());
        QVERIFY(!QFile::exists(fixture.directory.filePath("overlap")));
    }
    void litecoinNativeRecoveryBindsRoleTermsAndConfirmation() {
#ifdef Q_OS_LINUX
        for (const int scenario:{0,1,2,3,4,5,6,7,8,9,10,12,13,14,15,16,17,18}) {
            QTemporaryDir dir;QVERIFY(dir.isValid());
            const auto program=dir.path()+"/helper",quotePath=dir.path()+"/quote",rpcPath=dir.path()+"/rpc";
            const auto startPath=dir.path()+"/startup",fundingPath=dir.path()+"/funding",casePath=dir.path()+"/case";
            const auto write=[](const QString &path,const QByteArray &data) {
                QFile file(path);return file.open(QIODevice::WriteOnly|QIODevice::Truncate)
                    && file.setPermissions(QFile::ReadOwner|QFile::WriteOwner) && file.write(data)==data.size();
            };
            const auto json=[](const QJsonObject &value) {return QJsonDocument(value).toJson(QJsonDocument::Compact);};
            const auto trade=QUuid::createUuid().toString(QUuid::WithoutBraces);
            const QJsonObject terms{{"schema","monzero-native-ltc-xmz-quote-v2"},{"swapId",trade},
                {"ltcNetwork","ltc-regtest"},{"xmzGenesis",QString(64,'b')},{"ltcAtoms","100"},{"xmzAtoms","200"},
                {"ltcPayout","rltc1q"+QString(38,'q')},{"ltcRefund","rltc1q"+QString(38,'p')},
                {"xmzPayout","fixture-payout"},{"xmzRefund","fixture-refund"},{"ltcConfirmations","2"},
                {"ltcCancelFeeAtoms","1"},{"ltcPunishFeeAtoms","2"},{"ltcRefundFeeAtoms","3"},
                // An existing trade must remain recoverable after commercial quote expiry.
                {"expiresAt",QString::number(QDateTime::currentSecsSinceEpoch()+(scenario==10?-3600:3600))}};
            QVERIFY(write(quotePath,json({{"schema","monzero-ltc-signed-quote-envelope-v1"},
                {"payload",QString::fromUtf8(json(terms))},{"ltcSignature",QString(128,'a')},{"xmzSignature",QString(128,'b')}})));
            QVERIFY(write(rpcPath,json({{"schema","monzero-private-ltc-funding-rpc-v1"}})));
            QVERIFY(write(casePath,QByteArray::number(scenario)));
            // Synthetic helper replies test app validation, not signatures or node execution.
            const QByteArray script=R"PY(#!/usr/bin/python3
import json,sys,hashlib,os
root=os.path.dirname(sys.argv[0])
r=json.load(sys.stdin)
c=json.load(open(root+'/startup'))
e=json.load(open(c['startQuoteFile']))
t=json.loads(e['payload'])
q=hashlib.sha256(t['schema'].encode()+b'\0'+e['payload'].encode()).hexdigest()
mode=sys.argv[1].removeprefix('--').split('-')
assert mode[:2]==['native','recovery']
kind,op=mode[2:4]
assert kind in ['cancel','punish'] and op in ['review','submit','check']
assert r['schema']=='monzero-ltc-native-recovery-'+kind+'-'+op+'-request-v1'
case=int(open(root+'/case').read())
s={k:t[k] for k in ['ltcNetwork','xmzGenesis','ltcAtoms','xmzAtoms','ltcPayout','ltcRefund','xmzPayout','xmzRefund']}
s.update(schema='monzero-ltc-journal-status-v1',tradeId=c['tradeId'],role='native-funder',quoteCommitment=q,keysReady=True,recoveryIntentRetained=True,nativeClaimRetained=False,nativeRefundRetained=False,journalValidated=True,chainObserved=False,executable=False)
for k in ['nativeFunding','litecoinRedemption','nativePayout','nativeRefundPayout']: s[k]={'prepared':False,'attempted':False,'acknowledged':False}
s['litecoinRecovery']={k:{'attempted':False,'acknowledged':False} for k in ['cancel','punish']}
d={'schema':'monzero-ltc-recovery-spend-review-v1','tradeId':c['tradeId'],'quoteCommitment':q,'journalCommitment':'c'*64,'recoveryCommitment':'d'*64,'transactionCommitment':'e'*64,'dispatchCommitment':None,'operation':kind,'action':'send','txid':'f'*64,'wtxid':'1'*64,'inputTxid':'2'*64,'inputVout':'0','sequence':'10','destination':t['ltcPayout'],'inputAtoms':'99' if kind=='punish' else '100','amountAtoms':'97' if kind=='punish' else '99','feeAtoms':'2' if kind=='punish' else '1','chainObserved':False}
if case==1: d['destination']=t['ltcRefund']
if case==2: d['amountAtoms']='96'
if case==3: d.update(amountAtoms='98',feeAtoms='1')
if case==4: d['operation']='refund'
if case==5: s['role']='litecoin-funder'
if case==9: s['quoteCommitment']='9'*64
h=hashlib.sha256(b'MONZERO-LTC-RECOVERY-SPEND-APPROVAL-V1\0'+json.dumps(d,sort_keys=True,separators=(',',':')).encode()).hexdigest()
response={'schema':'monzero-ltc-native-recovery-'+kind+'-'+op+'-response-v1','requestId':r['requestId'],'snapshot':s}
if case==6: response['schema']=response['schema'].replace('native-recovery','recovery')
if op=='review': response['review']={'details':d,'commitment':'0'*64 if case==7 else h}
if op=='submit':
 assert r['commitment']==h
 open(root+'/submitted','w').close()
 s['litecoinRecovery'][kind]={'attempted':True,'acknowledged':True}
 response['outcome']={'state':'acknowledged','txid':d['txid']}
 if case==12: response['outcome']['txid']='8'*64
 if case==13: s['litecoinRecovery'][kind]['acknowledged']=False
 if case in [14,15]:
  response['outcome']['state']='uncertain' if case==14 else 'mempool'
  s['litecoinRecovery'][kind]['acknowledged']=False
 if case==16: sys.exit(1) # Simulate lost reply after the helper accepted submission.
 if case==17: s['litecoinRecovery'][kind]={'attempted':False,'acknowledged':False}
 if case==18: response['requestId']='wrong'
if op=='check':
 if case==11: sys.exit(1)
 response['observation']={'schema':'monzero-ltc-recovery-confirmation-v1','tradeId':c['tradeId'],'quoteCommitment':q,'operation':kind,'txid':d['txid'],'wtxid':d['wtxid'],'block':'3'*64,'tip':'4'*64,'confirmations':'2','requiredConfirmations':'2','chainObserved':True}
sys.stdout.write(json.dumps(response,sort_keys=True,separators=(',',':')))
)PY";
            QVERIFY(write(program,script));QVERIFY(QFile::setPermissions(program,QFile::ReadOwner|QFile::WriteOwner|QFile::ExeOwner));
            QJsonObject config{{"schema","monzero-private-ltc-journal-v5"},{"helper",program},
                {"helperDigest",QString::fromLatin1(QCryptographicHash::hash(script,QCryptographicHash::Sha256).toHex())},
                {"tradeId",trade},{"role","native-funder"},{"metadataDirectory",dir.path()},{"snapshotDirectory",dir.path()},
                {"pins",QJsonArray{}},{"policy",QJsonObject{{"ltc_network","ltc-regtest"},{"ltc_confirmations",2},{"xmz_confirmations",10}}},
                {"startQuoteFile",quotePath}};
            QVERIFY(write(startPath,json(config)));
            config.remove("startQuoteFile");config.insert("schema","monzero-private-ltc-journal-v4");config.insert("fundingRpcFile",rpcPath);
            for (const auto key:{"tradeId","role","metadataDirectory","helperDigest"}) {
                auto changed=config;changed.insert(key,"changed");QVERIFY(write(fundingPath,json(changed)));
                LitecoinReservationJob rejected;QVERIFY(!rejected.configure(fundingPath,startPath));
            }
            QVERIFY(write(fundingPath,json(config)));
            LitecoinReservationJob job;QVERIFY(job.configure(fundingPath,startPath));
            QCOMPARE(job.status().value("role").toString(),QString("native-funder"));
            QVERIFY(!job.status().value("reservationConfigured").toBool());
            QVERIFY(!job.status().value("fundingReviewAvailable").toBool());
            QVERIFY(!job.prepare());QVERIFY(!job.reviewFunding());QVERIFY(!job.reviewRecovery("refund"));QVERIFY(!job.checkRecovery("refund"));
            QVERIFY(!job.submitRecovery(QString(64,'0')));
            QVERIFY(job.reviewRecovery("punish"));QVERIFY(!job.reviewRecovery("cancel"));
            QTRY_VERIFY_WITH_TIMEOUT(!job.status().value("busy").toBool(),10000);
            if (scenario!=0 && scenario!=8 && scenario<10) {
                QVERIFY(!job.status().value("recoverySubmissionAvailable").toBool());
                QCOMPARE(job.status().value("recoveryState").toString(),QString("unknown"));continue;
            }
            QCOMPARE(job.status().value("recoveryState").toString(),QString("reviewed"));
            const auto commitment=job.status().value("recoveryReview").toMap().value("commitment").toString();
            QVERIFY(!job.submitRecovery(QString(64,'0')));
            if (scenario==8) {
                QVERIFY(write(rpcPath,"{}"));QVERIFY(!job.submitRecovery(commitment));
                QVERIFY(!job.status().value("recoverySubmissionAvailable").toBool());QVERIFY(!QFile::exists(dir.path()+"/submitted"));continue;
            }
            QVERIFY(job.submitRecovery(commitment));QVERIFY(!job.submitRecovery(commitment));
            QTRY_VERIFY_WITH_TIMEOUT(!job.status().value("busy").toBool(),10000);
            QVERIFY(QFile::exists(dir.path()+"/submitted"));
            if (scenario>=12) {
                const QString expected=scenario==14?"uncertain":scenario==15?"mempool":"unknown";
                QCOMPARE(job.status().value("recoveryState").toString(),expected);
                QVERIFY(!job.status().value("recoverySubmissionAvailable").toBool());
                QVERIFY(!job.submitRecovery(commitment));
                QVERIFY(job.status().value("recoveryObservation").toMap().isEmpty());
                QCOMPARE(job.status().value("recoveryCheckState").toString(),QString("not-checked"));
                const auto submission=job.status().value("recoverySubmission").toMap();
                if (expected=="unknown") QVERIFY(submission.isEmpty());
                else QCOMPARE(submission.value("state").toString(),expected);
                // A transport failure is not permission to replay the old approval.
                // Retained recovery remains accessible through a fresh review.
                QVERIFY(job.reviewRecovery("punish"));
                QTRY_VERIFY_WITH_TIMEOUT(!job.status().value("busy").toBool(),10000);
                QCOMPARE(job.status().value("recoveryState").toString(),QString("reviewed"));
                continue;
            }
            QCOMPARE(job.status().value("recoveryState").toString(),QString("acknowledged"));
            QVERIFY(job.checkRecovery("punish"));
            QTRY_VERIFY_WITH_TIMEOUT(!job.status().value("busy").toBool(),10000);
            QCOMPARE(job.status().value("recoveryCheckState").toString(),QString("confirmed"));
            QVERIFY(write(casePath,"11"));QVERIFY(job.checkRecovery("punish"));
            QVERIFY(job.status().value("recoveryObservation").toMap().isEmpty());
            QTRY_VERIFY_WITH_TIMEOUT(!job.status().value("busy").toBool(),10000);
            QCOMPARE(job.status().value("recoveryCheckState").toString(),QString("unknown"));
            QVERIFY(write(casePath,"0"));QVERIFY(job.reviewRecovery("cancel"));
            QTRY_VERIFY_WITH_TIMEOUT(!job.status().value("busy").toBool(),10000);
            QCOMPARE(job.status().value("recoveryState").toString(),QString("reviewed"));
            const auto cancelCommitment=job.status().value("recoveryReview").toMap().value("commitment").toString();
            QVERIFY(job.submitRecovery(cancelCommitment));
            QTRY_VERIFY_WITH_TIMEOUT(!job.status().value("busy").toBool(),10000);
            QCOMPARE(job.status().value("recoveryState").toString(),QString("acknowledged"));
            QVERIFY(job.checkRecovery("cancel"));
            QTRY_VERIFY_WITH_TIMEOUT(!job.status().value("busy").toBool(),10000);
            QCOMPARE(job.status().value("recoveryCheckState").toString(),QString("confirmed"));
        }
#endif
    }
    void litecoinStartupBindsReviewAndPreservesUnknownOutcomes() {
#ifdef Q_OS_LINUX
        const QString trade="12345678-1234-4234-8234-123456789abc";
        for (int testCase=0;testCase<14;++testCase) {
            QTemporaryDir dir;QVERIFY(dir.isValid());
            QJsonObject terms{{"schema","monzero-native-ltc-xmz-quote-v2"},{"swapId",trade},{"ltcNetwork","ltc-regtest"},
                {"xmzGenesis",QString(64,'b')},{"ltcAtoms","18446744073709551615"},{"xmzAtoms","200000000000"},
                {"xmzPayoutAtoms","100000000000"},{"ltcPayout","fixture-ltc-payout"},{"ltcRefund","fixture-ltc-refund"},
                {"xmzPayout","fixture-xmz-payout"},{"xmzRefund","fixture-xmz-refund"},
                {"expiresAt",QString::number(QDateTime::currentSecsSinceEpoch()+(testCase==13?-3600:testCase==11?3:3600))}};
            for (const auto &key:{"xmzClaimFeeMaxAtoms","xmzRefundFeeMaxAtoms","ltcFundingFeeMaxAtoms","xmzNativeFeeMaxAtoms",
                "ltcCancelFeeAtoms","ltcRefundFeeAtoms","ltcRedeemFeeAtoms","ltcPunishFeeAtoms","ltcEarlyRefundFeeAtoms",
                "ltcMinimumOutputAtoms","ltcMinimumRelayFeeAtomsPerKb","appFeeXmzAtoms"}) terms.insert(key,"0");
            const QJsonObject policy{{"ltc_network","ltc-regtest"}};
            const QString quotePath=dir.path()+"/quote.json",program=dir.path()+"/helper",path=dir.path()+"/config.json";
            const auto writePrivate=[](const QString &name,const QByteArray &bytes) {
                QFile file(name);return file.open(QIODevice::WriteOnly|QIODevice::Truncate)
                    && file.setPermissions(QFile::ReadOwner|QFile::WriteOwner) && file.write(bytes)==bytes.size();
            };
            QVERIFY(writePrivate(quotePath,QJsonDocument(QJsonObject{{"schema","monzero-ltc-signed-quote-envelope-v1"},
                {"payload",QString::fromUtf8(QJsonDocument(terms).toJson(QJsonDocument::Compact))},
                {"ltcSignature",QString(128,'a')},{"xmzSignature",QString(128,'b')}}).toJson(QJsonDocument::Compact)));
            // Synthetic transport replies: signature verification is tested with
            // the real native helper in actualLitecoinStartup.
            QByteArray script=R"PY(#!/usr/bin/python3
import json,sys,hashlib
r=json.load(sys.stdin)
c=json.load(open(sys.argv[-1]))
t=json.loads(json.load(open(c['startQuoteFile']))['payload'])
d={'schema':'monzero-ltc-trade-start-review-v1','role':c['role'],'terms':t,'policy':c['policy'],'quoteCommitment':'a'*64,'chainObserved':False,'executable':False}
case=$CASE
if case==2: d['terms']=dict(t,ltcAtoms='2')
if case==3: d['policy']=dict(c['policy'],extra=1)
if case==4: d['role']='litecoin-funder'
if case==6: d['chainObserved']=True
h=hashlib.sha256(b'MONZERO-LTC-TRADE-START-APPROVAL-V1\0'+json.dumps(d,sort_keys=True,separators=(',',':')).encode()).hexdigest()
review={'details':d,'commitment':h if case!=1 else '0'*64}
s={k:t[k] for k in ['ltcNetwork','xmzGenesis','ltcAtoms','xmzAtoms','ltcPayout','ltcRefund','xmzPayout','xmzRefund']}
s.update(schema='monzero-ltc-journal-status-v1',tradeId=c['tradeId'],role=c['role'],quoteCommitment='a'*64,keysReady=False,recoveryIntentRetained=False,nativeClaimRetained=False,nativeRefundRetained=False,journalValidated=True,chainObserved=False,executable=False)
for k in ['nativeFunding','litecoinRedemption','nativePayout','nativeRefundPayout']: s[k]={'prepared':False,'attempted':False,'acknowledged':False}
s['litecoinRecovery']={k:{'attempted':False,'acknowledged':False} for k in ['cancel','punish']}
response={'schema':'monzero-ltc-start-review-response-v1','requestId':r['requestId'],'review':review}
if case==5: response['requestId']='wrong'
if r['schema']=='monzero-ltc-start-submit-request-v1':
 open(sys.argv[0]+'.submitted','w').close()
 if case==7: sys.exit(1)
 response.update(schema='monzero-ltc-start-submit-response-v1',snapshot=s)
 if case==8: response['review']['details']['quoteCommitment']='c'*64
 if case==9: response['snapshot']['ltcAtoms']='3'
 if case==12:
  with open(c['startQuoteFile'],'a') as out: out.write(' ')
if r['schema']=='monzero-ltc-journal-request-v1': response={'schema':'monzero-ltc-journal-response-v1','requestId':r['requestId'],'snapshot':s}
sys.stdout.write(json.dumps(response,sort_keys=True,separators=(',',':')))
)PY";
            script.replace("$CASE",QByteArray::number(testCase));
            QVERIFY(writePrivate(program,script));QVERIFY(QFile::setPermissions(program,QFile::ReadOwner|QFile::WriteOwner|QFile::ExeOwner));
            const auto digest=QString::fromLatin1(QCryptographicHash::hash(script,QCryptographicHash::Sha256).toHex());
            QVERIFY(writePrivate(path,QJsonDocument(QJsonObject{{"schema","monzero-private-ltc-journal-v5"},{"startQuoteFile",quotePath},
                {"helper",program},{"helperDigest",digest},{"tradeId",trade},{"role","native-funder"},
                {"metadataDirectory",dir.path()},{"snapshotDirectory",dir.path()},{"pins",QJsonArray{}},{"policy",policy}}).toJson(QJsonDocument::Compact)));
            LitecoinJournalJob job;QVERIFY(job.configure(path));QVERIFY(!job.submitStart(QString(64,'0')));
            QVERIFY(job.reviewStart());QVERIFY(!job.reviewStart());
            QTRY_VERIFY_WITH_TIMEOUT(!job.status().value("busy").toBool(),10000);
            if ((testCase>=1 && testCase<=6) || testCase==13) {
                QCOMPARE(job.status().value("startState").toString(),QString("unverified"));
                QVERIFY(!job.status().value("startSubmissionAvailable").toBool());continue;
            }
            QCOMPARE(job.status().value("startState").toString(),QString("reviewed"));
            const auto review=job.status().value("startReview").toMap();
            QCOMPARE(review.value("amounts").toMap().value("ltcAtoms").toString(),QString("184467440737.09551615"));
            const auto commitment=review.value("commitment").toString();
            QVERIFY(!job.submitStart(QString(64,'0')));QVERIFY(!job.submitFunding(commitment));QVERIFY(!job.submitPayout(commitment));
            if (testCase==10) {QFile quote(quotePath);QVERIFY(quote.open(QIODevice::Append));quote.write(" ");quote.close();}
            if (testCase==11) QTest::qWait(3100);
            if (testCase==10 || testCase==11) {
                QVERIFY(!job.submitStart(commitment));QVERIFY(!QFile::exists(program+".submitted"));
                QVERIFY(!job.status().value("startSubmissionAvailable").toBool());continue;
            }
            QVERIFY(job.submitStart(commitment));QVERIFY(!job.submitStart(commitment));
            QTRY_VERIFY_WITH_TIMEOUT(!job.status().value("busy").toBool(),10000);
            QVERIFY(QFile::exists(program+".submitted"));
            QCOMPARE(job.status().value("startState").toString(),testCase==0?QString("saved"):QString("unknown"));
            QVERIFY(!job.reviewStart());QVERIFY(!job.submitStart(commitment));
            QVERIFY(!job.status().value("startSubmissionAvailable").toBool());QVERIFY(!job.status().value("executable").toBool());
            if (testCase==0) {
                LitecoinJournalJob resumed;QVERIFY(resumed.configure(path));QVERIFY(resumed.refresh());
                QTRY_VERIFY_WITH_TIMEOUT(!resumed.status().value("busy").toBool(),10000);
                QCOMPARE(resumed.status().value("startState").toString(),QString("saved"));QVERIFY(!resumed.reviewStart());
            }
        }
#endif
    }
    void litecoinIdentitySignaturesStayInTheirProtocol() {
        OfferIdentity identity;
        const QByteArray domain("monzero-ltc-xmz-key-exchange-v1");
        QCOMPARE(identity.signLitecoinNegotiation("fixture"),identity.sign("fixture",domain));
        QVERIFY(identity.signLitecoinNegotiation({}).isEmpty());
        QVERIFY(identity.signLitecoinNegotiation(QByteArray(200001,'x')).isEmpty());
        const QByteArray frame(200000,'x');
        const auto signature=identity.signLitecoinNegotiation(frame);
        QCOMPARE(signature.size(),64);QVERIFY(identity.sign(frame,domain).isEmpty());
        const auto message=QByteArray("MONZERO-DEX-OFFER-V1\n")+QByteArray::number(domain.size())+":"+domain
            +QByteArray::number(frame.size())+":"+frame;
        const auto key=identity.publicKey();
        QCOMPARE(crypto_sign_verify_detached(reinterpret_cast<const unsigned char *>(signature.constData()),
            reinterpret_cast<const unsigned char *>(message.constData()),message.size(),
            reinterpret_cast<const unsigned char *>(key.constData())),0);
        QVERIFY(!OfferIdentity::verify("fixture","wrong-protocol",key,identity.signLitecoinNegotiation("fixture")));
    }
    void actualLitecoinAppSetup() {
        const auto fixture=QString::fromLocal8Bit(qgetenv("MONZERO_LTC_APP_FIXTURE"));
        if (fixture.isEmpty()) QSKIP("Requires owned paired-chain app phase configurations");
        QFile input(fixture);QVERIFY(input.open(QIODevice::ReadOnly));
        const auto request=QJsonDocument::fromJson(input.read(16385)).object();input.close();
        // Live-chain driver: choose the stage before any engine reads configuration.
        if (request.contains("ltcNetwork")) {
            DexDeployment::resetForTesting();
            QVERIFY(DexDeployment::selectLitecoinStage(request.value("ltcNetwork").toString()));
        }
        if (request.contains("appConfigFile")) {
            // A ready-made app configuration, as the trade kit writes it: one
            // trader, configured only from its own files, nothing provisioned here.
            const auto only=request.value("residentRole").toString();QVERIFY(only=="alice" || only=="bob");
            DexEngine alice,bob;auto &engine=only=="alice"?alice:bob;
            if (request.contains("controlPublicKey")) {
                QVERIFY(engine.riskControl()->setLedgerFile(QDir(request.value("residentDirectory").toString()).filePath(only+"-started-trades.json")));
                QVERIFY(engine.riskControl()->setPublicKey(request.value("controlPublicKey").toString()));
                QVERIFY(engine.riskControl()->loadControlFile(request.value("controlFile").toString()));
            }
            QVERIFY(engine.configureLitecoinApp(request.value("appConfigFile").toString()));
            runLitecoinAppFixture(alice,bob,QDir(request.value("residentDirectory").toString()),{only});
            return;
        }
        const bool initial=request.value("initialStartup").toBool();
        QTemporaryDir temporary;QVERIFY(temporary.isValid());
        QDir tls(request.value("appDirectory").toString(temporary.path()));QVERIFY(tls.exists());
        const bool provision=!QFile::exists(tls.filePath("alice-app.json"));
        const auto write=[](const QString &path,const QByteArray &bytes) {
            QSaveFile file(path);return file.open(QIODevice::WriteOnly) && file.setPermissions(QFile::ReadOwner|QFile::WriteOwner)
                && file.write(bytes)==bytes.size() && file.commit();};
        const auto read=[](const QString &path) {QFile file(path);return file.open(QIODevice::ReadOnly)?file.readAll():QByteArray{};};
        QList<QSslCertificate> certificates;const QStringList names{"alice","bob"};
        for (const auto &name:names) {
            if (provision) {
                QProcess openssl;openssl.start("openssl",{"req","-x509","-newkey","rsa:2048","-nodes","-keyout",tls.filePath(name+".key"),
                    "-out",tls.filePath(name+".crt"),"-days","1","-subj","/CN=localhost","-addext","subjectAltName=DNS:localhost"});
                QVERIFY(openssl.waitForFinished(15000));QCOMPARE(openssl.exitCode(),0);
                QVERIFY(QFile::setPermissions(tls.filePath(name+".key"),QFile::ReadOwner|QFile::WriteOwner));
                QVERIFY(QFile::setPermissions(tls.filePath(name+".crt"),QFile::ReadOwner|QFile::WriteOwner));
                QVERIFY(write(tls.filePath(name+".password"),request.value(name+"Passphrase").toString().toUtf8()));
            }
            certificates.append(QSslCertificate(read(tls.filePath(name+".crt"))));
        }
        if (provision) QVERIFY(write(tls.filePath("ca.pem"),certificates[0].toPem()+certificates[1].toPem()));
        QTcpServer probe;QVERIFY(probe.listen(QHostAddress::LocalHost,0));
        const auto port=provision?probe.serverPort():static_cast<quint16>(QJsonDocument::fromJson(read(tls.filePath("alice-peer.json"))).object().value("port").toInt());
        probe.close();
        QMap<QString,QByteArray> manifests;
        for (int index=0;index<2;++index) {
            const auto name=names[index];
            const QJsonObject peer{{"schema","monzero-private-ltc-peer-v2"},{"mode",index==0?"listen":"connect"},
                {"address",index==0?request.value("listenAddress").toString("127.0.0.1"):request.value("peerAddress").toString("127.0.0.1")},
                {"port",port},{"peerName","localhost"},
                {"peerCertificateSha256",QString::fromLatin1(certificates[1-index].digest(QCryptographicHash::Sha256).toHex())},
                {"certificateFile",tls.filePath(name+".crt")},{"privateKeyFile",tls.filePath(name+".key")},{"caFile",tls.filePath("ca.pem")},
                {"identityFile",request.value(name+"Identity")},{"passphraseFile",tls.filePath(name+".password")},
                {"settlementConfigFile",request.value(name+"SettlementConfig")}};
            const auto peerBytes=QJsonDocument(peer).toJson(QJsonDocument::Compact);
            if (provision) QVERIFY(write(tls.filePath(name+"-peer.json"),peerBytes));
            else QCOMPARE(read(tls.filePath(name+"-peer.json")),peerBytes);
            const QJsonObject manifest{{"schema","monzero-private-ltc-app-v1"},{"journalConfigFile",request.value(name+"Config")},
                {"peerConfigFile",tls.filePath(name+"-peer.json")},{"paymentConfigFile",request.value(name+"PaymentConfig")},
                {index==0?"fundingConfigFile":"reservationConfigFile",request.value(index==0?"aliceSettlementConfig":"reservationConfig")}};
            const auto bytes=QJsonDocument(manifest).toJson(QJsonDocument::Compact);manifests.insert(name,bytes);
            if (provision) QVERIFY(write(tls.filePath(name+"-app.json"),bytes));
            else QCOMPARE(read(tls.filePath(name+"-app.json")),bytes);
            // Other valid-looking local phase data must not cross the trade boundary.
            const auto payment=QJsonDocument::fromJson(read(request.value(name+"PaymentConfig").toString())).object();
            for (const auto key:{"tradeId","role","policy","pins","metadataDirectory","snapshotDirectory","helperDigest"}) {
                auto changed=payment;changed.insert(key,QString("different-configuration"));
                QVERIFY(write(tls.filePath("changed-payment.json"),QJsonDocument(changed).toJson(QJsonDocument::Compact)));
                auto bad=manifest;bad.insert("paymentConfigFile",tls.filePath("changed-payment.json"));
                QVERIFY(write(tls.filePath("bad-app.json"),QJsonDocument(bad).toJson(QJsonDocument::Compact)));
                DexEngine rejected;QVERIFY(!rejected.configureLitecoinApp(tls.filePath("bad-app.json")));
                QVERIFY(!rejected.litecoinAppStatus().value("configured").toBool());
            }
        }
        const auto retained=[&] {
            QMap<QString,QByteArray> files;
            for (const auto &name:names) {
                const auto config=QJsonDocument::fromJson(read(request.value(name+"Config").toString())).object();
                for (const auto key:{"metadataDirectory","snapshotDirectory"}) {
                    const QDir dir(config.value(key).toString());
                    for (const auto &file:dir.entryInfoList(QDir::Files)) files.insert(file.absoluteFilePath(),read(file.absoluteFilePath()));
                }
            }return files;
        };
        if (request.contains("residentDirectory")) {
            QCOMPARE(retained().isEmpty(),!request.value("resumeResident").toBool());
            DexEngine alice,bob;
            if (request.contains("controlPublicKey")) {
                // Testnet starts need the signed operator document, exactly as the app.
                for (auto *engine:{&alice,&bob}) {
                    const auto name=engine==&alice?QString("alice"):QString("bob");
                    QVERIFY(engine->riskControl()->setLedgerFile(QDir(request.value("residentDirectory").toString()).filePath(name+"-started-trades.json")));
                    QVERIFY(engine->riskControl()->setPublicKey(request.value("controlPublicKey").toString()));
                    // A reopened trade may outlive its document; the app checks it only before new trades.
                    const bool loaded=engine->riskControl()->loadControlFile(request.value("controlFile").toString());
                    QVERIFY(loaded || request.value("resumeResident").toBool());
                }
            }
            // residentRole: host one trader per process (two processes or machines).
            const auto only=request.value("residentRole").toString();
            QVERIFY(only.isEmpty() || only=="alice" || only=="bob");
            const QStringList roles=only.isEmpty()?QStringList{"alice","bob"}:QStringList{only};
            if (roles.contains("alice")) QVERIFY(alice.configureLitecoinApp(tls.filePath("alice-app.json")));
            if (roles.contains("bob")) QVERIFY(bob.configureLitecoinApp(tls.filePath("bob-app.json")));
            runLitecoinAppFixture(alice,bob,QDir(request.value("residentDirectory").toString()),roles);
            return;
        }
        if (initial) {
            QVERIFY(retained().isEmpty());
            QMap<QString,QByteArray> started;
            for (int round=0;round<2;++round) {
                DexEngine alice,bob;
                QVERIFY(alice.configureLitecoinApp(tls.filePath("alice-app.json")));
                QVERIFY(bob.configureLitecoinApp(tls.filePath("bob-app.json")));
                QTest::qWait(20);
                QVERIFY(probe.listen(QHostAddress::LocalHost,port));probe.close();
                for (auto *engine:{&alice,&bob}) {
                    QCOMPARE(engine->litecoinNegotiationStatus().value("state").toString(),QString("configured"));
                    if (round==0) {
                        QVERIFY(!engine->submitLitecoinStart(QString(64,'0')));
                        QVERIFY(!engine->prepareLitecoinFunding());
                        QVERIFY(!engine->prepareLitecoinPayout());QVERIFY(!engine->prepareLitecoinRefund());
                        QVERIFY(!engine->submitLitecoinFunding(QString(64,'0')));
                        QVERIFY(!engine->submitLitecoinPayout(QString(64,'0')));QVERIFY(!engine->submitLitecoinRefund(QString(64,'0')));
                        QVERIFY(engine->requestLitecoinStartReview());
                        QVERIFY(!engine->requestLitecoinPhaseCheck("payment"));
                        QTRY_VERIFY_WITH_TIMEOUT(!engine->litecoinAppStatus().value("busy").toBool(),180000);
                        const auto review=engine->litecoinJournalStatus().value("startReview").toMap();QVERIFY(!review.isEmpty());
                        QCOMPARE(engine->litecoinNegotiationStatus().value("state").toString(),QString("configured"));
                        if (engine==&alice) {QVERIFY(retained().isEmpty());QVERIFY(probe.listen(QHostAddress::LocalHost,port));probe.close();}
                        QVERIFY(engine->submitLitecoinStart(review.value("commitment").toString()));
                    } else QVERIFY(engine->requestLitecoinJournalCheck());
                    QTRY_COMPARE_WITH_TIMEOUT(engine->litecoinJournalStatus().value("startState").toString(),QString("saved"),180000);
                    if (engine==&alice) QTRY_COMPARE_WITH_TIMEOUT(alice.litecoinNegotiationStatus().value("state").toString(),QString("waiting-for-connection"),10000);
                }
                QTRY_VERIFY_WITH_TIMEOUT((alice.litecoinNegotiationStatus().value("complete").toBool() && bob.litecoinNegotiationStatus().value("complete").toBool())
                    || alice.litecoinNegotiationStatus().value("state")=="unknown" || bob.litecoinNegotiationStatus().value("state")=="unknown",300000);
                QVERIFY(alice.litecoinNegotiationStatus().value("complete").toBool());QVERIFY(bob.litecoinNegotiationStatus().value("complete").toBool());
                QVERIFY(!alice.requestLitecoinStartReview());QVERIFY(!bob.requestLitecoinStartReview());
                QVERIFY(!retained().isEmpty());
                if (round==0) started=retained();else QCOMPARE(retained(),started);
            }
            QFile result(QString::fromLocal8Bit(qgetenv("MONZERO_LTC_APP_RESULT")));QVERIFY(result.open(QIODevice::WriteOnly|QIODevice::NewOnly));
            QVERIFY(result.setPermissions(QFile::ReadOwner|QFile::WriteOwner));
            const auto bytes=QJsonDocument(QJsonObject{{"schema","monzero-ltc-app-startup-fixture-v1"},{"deferredUntilSaved",true},
                {"startedAfterApproval",true},{"prematurePaymentsRejected",true},{"restartVerified",true},{"executable",false}}).toJson(QJsonDocument::Compact);
            QCOMPARE(result.write(bytes),qint64(bytes.size()));return;
        }
        const auto saved=retained();
        for (int round=0;round<2;++round) {
            DexEngine alice,bob;
            QVERIFY(alice.configureLitecoinApp(tls.filePath("alice-app.json")));
            QVERIFY(bob.configureLitecoinApp(tls.filePath("bob-app.json")));
            QVERIFY(!alice.configureLitecoinApp(tls.filePath("alice-app.json")));
            for (auto *engine:{&alice,&bob}) {
                QVERIFY(engine->litecoinAppStatus().value("configured").toBool());
                QVERIFY(engine->requestLitecoinPhaseCheck("payment"));
                QVERIFY(!engine->requestLitecoinPhaseCheck("funding"));
                QVERIFY(!engine->requestLitecoinJournalCheck());
                QTRY_VERIFY_WITH_TIMEOUT(!engine->litecoinAppStatus().value("busy").toBool(),180000);
                QVERIFY(engine->litecoinPaymentStatus().value("valid").toBool());
                QVERIFY(engine->litecoinPaymentStatus().value("walletRecoveryConfigured").toBool());
                QVERIFY(!engine->litecoinJournalStatus().value("valid").toBool());
            }
            QVERIFY(alice.requestLitecoinPhaseCheck("funding"));
            QTRY_VERIFY_WITH_TIMEOUT(!alice.litecoinAppStatus().value("busy").toBool(),180000);
            QVERIFY(alice.litecoinFundingStatus().value("valid").toBool());
            QVERIFY(alice.requestLitecoinFundingReview(true));
            QTRY_VERIFY_WITH_TIMEOUT(!alice.litecoinAppStatus().value("busy").toBool(),180000);
            QVERIFY(!alice.litecoinFundingStatus().value("fundingReview").toMap().isEmpty());
            QVERIFY(!bob.requestLitecoinPhaseCheck("funding"));
            for (auto *engine:{&alice,&bob}) {
                QVERIFY(engine->requestLitecoinJournalCheck());
                QTRY_COMPARE_WITH_TIMEOUT(engine->litecoinJournalStatus().value("startState").toString(),QString("saved"),180000);
                if (engine==&alice) QTRY_COMPARE_WITH_TIMEOUT(alice.litecoinNegotiationStatus().value("state").toString(),QString("waiting-for-connection"),10000);
            }
            QTRY_VERIFY_WITH_TIMEOUT((alice.litecoinNegotiationStatus().value("complete").toBool() && bob.litecoinNegotiationStatus().value("complete").toBool())
                || alice.litecoinNegotiationStatus().value("state")=="unknown" || bob.litecoinNegotiationStatus().value("state")=="unknown",300000);
            QVERIFY(alice.litecoinNegotiationStatus().value("complete").toBool());QVERIFY(bob.litecoinNegotiationStatus().value("complete").toBool());
            QTRY_VERIFY_WITH_TIMEOUT(!alice.litecoinAppStatus().value("busy").toBool() && !bob.litecoinAppStatus().value("busy").toBool(),180000);
            const bool refund=request.value("refundPath").toBool();auto &owner=refund?alice:bob;
            QVERIFY(refund?owner.requestLitecoinRefundReview(true):owner.requestLitecoinPayoutReview(true));
            QTRY_VERIFY_WITH_TIMEOUT(!owner.litecoinAppStatus().value("busy").toBool(),180000);
            QVERIFY(!owner.litecoinPaymentStatus().value(refund?"refundReview":"payoutReview").toMap().isEmpty());
            QVERIFY(refund?owner.checkLitecoinRefund():owner.checkLitecoinPayout());
            QTRY_VERIFY_WITH_TIMEOUT(!owner.litecoinAppStatus().value("busy").toBool(),180000);
            QCOMPARE(owner.litecoinPaymentStatus().value(refund?"refundCheckState":"payoutCheckState").toString(),QString("confirmed"));
            QCOMPARE(retained(),saved);
            QVERIFY(write(tls.filePath("alice-app.json"),"{}"));
            QVERIFY(!alice.requestLitecoinPhaseCheck("funding"));
            QCOMPARE(alice.litecoinAppStatus().value("state").toString(),QString("unknown"));
            QVERIFY(!alice.litecoinFundingStatus().value("valid").toBool());
            QVERIFY(alice.litecoinFundingStatus().value("fundingReview").toMap().isEmpty());
            QVERIFY(!alice.submitLitecoinFunding(QString(64,'0')));
            QCOMPARE(retained(),saved);QVERIFY(write(tls.filePath("alice-app.json"),manifests.value("alice")));
        }
        QFile result(QString::fromLocal8Bit(qgetenv("MONZERO_LTC_APP_RESULT")));QVERIFY(result.open(QIODevice::WriteOnly|QIODevice::NewOnly));
        QVERIFY(result.setPermissions(QFile::ReadOwner|QFile::WriteOwner));
        const auto bytes=QJsonDocument(QJsonObject{{"schema","monzero-ltc-app-fixture-v1"},{"bothRolesVerified",true},
            {"phaseIsolationVerified",true},{"changedSetupRejected",true},{"restartVerified",true},{"executable",false}}).toJson(QJsonDocument::Compact);
        QCOMPARE(result.write(bytes),qint64(bytes.size()));
    }
    void actualLitecoinPeerStartup() {
        const auto fixture=QString::fromLocal8Bit(qgetenv("MONZERO_LTC_PEER_STARTUP_FIXTURE"));
        if (fixture.isEmpty()) QSKIP("Requires private peer startup configuration and unstarted isolated trades");
        QFile input(fixture);QVERIFY(input.open(QIODevice::ReadOnly));
        const auto request=QJsonDocument::fromJson(input.read(16385)).object();input.close();
        QTemporaryDir tls;QVERIFY(tls.isValid());
        auto write=[](const QString &path,const QByteArray &bytes) {
            QSaveFile file(path);return file.open(QIODevice::WriteOnly) && file.setPermissions(QFile::ReadOwner|QFile::WriteOwner)
                && file.write(bytes)==bytes.size() && file.commit();};
        QList<QSslCertificate> certificates;
        QStringList names{"alice","bob"};
        for (const auto &name:names) {
            const auto cert=tls.filePath(name+".crt"),key=tls.filePath(name+".key");
            QProcess openssl;openssl.start("openssl",{"req","-x509","-newkey","rsa:2048","-nodes",
                "-keyout",key,"-out",cert,"-days","1","-subj","/CN=localhost","-addext","subjectAltName=DNS:localhost"});
            QVERIFY(openssl.waitForFinished(15000));QCOMPARE(openssl.exitCode(),0);
            QVERIFY(QFile::setPermissions(cert,QFile::ReadOwner|QFile::WriteOwner));
            QVERIFY(QFile::setPermissions(key,QFile::ReadOwner|QFile::WriteOwner));
            QFile file(cert);QVERIFY(file.open(QIODevice::ReadOnly));certificates.append(QSslCertificate(file.readAll()));
            QVERIFY(write(tls.filePath(name+".password"),request.value(name+"Passphrase").toString().toUtf8()));
        }
        const auto ca=tls.filePath("ca.pem");QVERIFY(write(ca,certificates.at(0).toPem()+certificates.at(1).toPem()));
        QTcpServer portProbe;QVERIFY(portProbe.listen(QHostAddress::LocalHost,0));const auto port=portProbe.serverPort();portProbe.close();
        QMap<QString,QJsonObject> configs;
        for (int index=0;index<2;++index) {
            const auto name=names.at(index);
            QJsonObject c{{"schema","monzero-private-ltc-peer-v1"},{"mode",index==0?"listen":"connect"},
                {"address","127.0.0.1"},{"port",port},{"peerName","localhost"},
                {"peerCertificateSha256",QString::fromLatin1(certificates.at(1-index).digest(QCryptographicHash::Sha256).toHex())},
                {"certificateFile",tls.filePath(name+".crt")},{"privateKeyFile",tls.filePath(name+".key")},{"caFile",ca},
                {"identityFile",request.value(name+"Identity")},{"passphraseFile",tls.filePath(name+".password")}};
            configs.insert(name,c);QVERIFY(write(tls.filePath(name+".json"),QJsonDocument(c).toJson(QJsonDocument::Compact)));
        }
        // Reject endpoint expansion, excess authority and incorrect identity
        // before opening any listener or accepting the startup configuration.
        const QList<QPair<QString,QJsonValue>> changes{{"address","0.0.0.0"},{"address","192.0.2.1"},{"address","localhost"},
            {"port",0},{"port",65536},{"port",1.5},{"mode","automatic"},{"peerName",""},
            {"peerCertificateSha256",QString(64,'0')},{"unexpected","authority"}};
        for (const auto &change:changes) {
            auto c=configs.value("alice");c.insert(change.first,change.second);
            const auto path=tls.filePath("invalid.json");QVERIFY(write(path,QJsonDocument(c).toJson(QJsonDocument::Compact)));
            DexEngine engine;LitecoinPeerStartup startup(engine);
            QVERIFY(!startup.configure(path,request.value("aliceConfig").toString()));
        }
        auto mismatched=configs.value("alice");mismatched["identityFile"]=request.value("bobIdentity");
        mismatched["passphraseFile"]=tls.filePath("bob.password");
        const auto invalid=tls.filePath("invalid.json");QVERIFY(write(invalid,QJsonDocument(mismatched).toJson(QJsonDocument::Compact)));
        {DexEngine engine;LitecoinPeerStartup startup(engine);QVERIFY(!startup.configure(invalid,request.value("aliceConfig").toString()));}
        auto retained=[&]() {QMap<QString,QByteArray> result;
            for (const auto &name:names) {
                QFile file(request.value(name+"Config").toString());if (!file.open(QIODevice::ReadOnly)) return QMap<QString,QByteArray>{};
                const auto c=QJsonDocument::fromJson(file.readAll()).object();
                for (const auto field:{"metadataDirectory","snapshotDirectory"}) {
                    QDir dir(c.value(field).toString());for (const auto &entry:dir.entryList(QDir::Files|QDir::Hidden|QDir::NoDotAndDotDot)) {
                        QFile item(dir.filePath(entry));if (!item.open(QIODevice::ReadOnly)) return QMap<QString,QByteArray>{};
                        result.insert(item.fileName(),item.readAll());
                    }
                }
            }return result;};
        QMap<QString,QByteArray> saved;
        for (int round=0;round<3;++round) {
            DexEngine alice,bob;LitecoinPeerStartup aliceStartup(alice),bobStartup(bob);
            QVERIFY(alice.configureLitecoinJournal(request.value("aliceConfig").toString()));
            QVERIFY(bob.configureLitecoinJournal(request.value("bobConfig").toString()));
            QVERIFY(aliceStartup.configure(tls.filePath("alice.json"),request.value("aliceConfig").toString()));
            QVERIFY(bobStartup.configure(tls.filePath("bob.json"),request.value("bobConfig").toString()));
            QTest::qWait(20);
            QCOMPARE(alice.litecoinNegotiationStatus().value("state").toString(),QString("configured"));
            QCOMPARE(bob.litecoinNegotiationStatus().value("state").toString(),QString("configured"));
            QVERIFY(portProbe.listen(QHostAddress::LocalHost,port));portProbe.close();
            if (round==1) {
                QVERIFY(write(tls.filePath("alice.password"),"changed after configuration"));
                QVERIFY(alice.requestLitecoinJournalCheck());
                QTRY_COMPARE_WITH_TIMEOUT(alice.litecoinNegotiationStatus().value("state").toString(),QString("unknown"),180000);
                QCOMPARE(retained(),saved);QVERIFY(portProbe.listen(QHostAddress::LocalHost,port));portProbe.close();
                QVERIFY(write(tls.filePath("alice.password"),request.value("alicePassphrase").toString().toUtf8()));
                continue;
            }
            for (auto *engine:{&alice,&bob}) {
                if (round==0) {
                    QVERIFY(engine->requestLitecoinStartReview());
                    QTRY_VERIFY_WITH_TIMEOUT(!engine->litecoinJournalStatus().value("busy").toBool(),180000);
                    const auto review=engine->litecoinJournalStatus().value("startReview").toMap();QVERIFY(!review.isEmpty());
                    QCOMPARE(engine->litecoinNegotiationStatus().value("state").toString(),QString("configured"));
                    QVERIFY(engine->submitLitecoinStart(review.value("commitment").toString()));
                } else QVERIFY(engine->requestLitecoinJournalCheck());
                QTRY_COMPARE_WITH_TIMEOUT(engine->litecoinJournalStatus().value("startState").toString(),QString("saved"),180000);
                if (engine==&alice) QTRY_COMPARE_WITH_TIMEOUT(alice.litecoinNegotiationStatus().value("state").toString(),QString("waiting-for-connection"),10000);
            }
            QTRY_VERIFY_WITH_TIMEOUT((alice.litecoinNegotiationStatus().value("complete").toBool() && bob.litecoinNegotiationStatus().value("complete").toBool())
                || alice.litecoinNegotiationStatus().value("state").toString()=="unknown" || bob.litecoinNegotiationStatus().value("state").toString()=="unknown",300000);
            QVERIFY2(alice.litecoinNegotiationStatus().value("complete").toBool(),qPrintable(alice.litecoinNegotiationStatus().value("state").toString()));
            QVERIFY2(bob.litecoinNegotiationStatus().value("complete").toBool(),qPrintable(bob.litecoinNegotiationStatus().value("state").toString()));
            QVERIFY(!alice.litecoinNegotiationStatus().value("executable").toBool());
            QVERIFY(!bob.litecoinNegotiationStatus().value("executable").toBool());
            QVERIFY(!alice.requestLitecoinStartReview());QVERIFY(!bob.requestLitecoinStartReview());
            if (round==0) saved=retained();else QCOMPARE(retained(),saved);
            QVERIFY(!saved.isEmpty());
        }
        QFile result(QString::fromLocal8Bit(qgetenv("MONZERO_LTC_PEER_STARTUP_RESULT")));
        QVERIFY(result.open(QIODevice::WriteOnly|QIODevice::NewOnly));QVERIFY(result.setPermissions(QFile::ReadOwner|QFile::WriteOwner));
        const auto bytes=QJsonDocument(QJsonObject{{"schema","monzero-ltc-peer-startup-fixture-v1"},{"deferredUntilSaved",true},
            {"startedAfterApproval",true},{"changedCredentialsRejected",true},{"restartResumeVerified",true},{"executable",false}}).toJson(QJsonDocument::Compact);
        QCOMPARE(result.write(bytes),qint64(bytes.size()));
    }
    void actualLitecoinNegotiationSession() {
        const auto fixture=QString::fromLocal8Bit(qgetenv("MONZERO_LTC_SESSION_FIXTURE"));
        if (fixture.isEmpty()) QSKIP("Requires owned isolated trade journals and encrypted identities");
        QFile input(fixture);QVERIFY(input.open(QIODevice::ReadOnly));
        const auto request=QJsonDocument::fromJson(input.read(16385)).object();input.close();
        const auto reservationConfig=request.value("reservationConfig").toString();
        const bool settlement=!request.value("aliceSettlementConfig").toString().isEmpty();
        const auto recoveryPsbt=request.value("recoveryPsbt").toString().toLatin1();
        QTemporaryDir tls;QVERIFY(tls.isValid());
        QList<QSslCertificate> certs;QList<QSslKey> keys;
        for (const auto name:{"alice","bob"}) {
            const auto certPath=tls.filePath(QString(name)+".crt"),keyPath=tls.filePath(QString(name)+".key");
            QProcess openssl;openssl.start("openssl",{"req","-x509","-newkey","rsa:2048","-nodes",
                "-keyout",keyPath,"-out",certPath,"-days","1","-subj","/CN=localhost","-addext","subjectAltName=DNS:localhost"});
            QVERIFY(openssl.waitForFinished(15000));QCOMPARE(openssl.exitCode(),0);
            QFile cert(certPath),key(keyPath);QVERIFY(cert.open(QIODevice::ReadOnly));QVERIFY(key.open(QIODevice::ReadOnly));
            certs.append(QSslCertificate(cert.readAll()));keys.append(QSslKey(key.readAll(),QSsl::Rsa));
        }
        auto configuration=[&](int index) {auto c=QSslConfiguration::defaultConfiguration();
            c.setCaCertificates(certs);c.setLocalCertificate(certs.at(index));c.setPrivateKey(keys.at(index));return c;};
        if (settlement) for (int index=0;index<2;++index) {
            const QString role=index==0?"alice":"bob",peer=index==0?"bob":"alice";
            const auto certificate=tls.filePath(role+".crt"),key=tls.filePath(role+".key"),ca=tls.filePath(peer+".crt");
            for (const auto &path:{certificate,key,ca}) QVERIFY(QFile::setPermissions(path,QFile::ReadOwner|QFile::WriteOwner));
            const auto passPath=tls.filePath(role+".password"),peerPath=tls.filePath(role+".peer.json");
            QFile pass(passPath);QVERIFY(pass.open(QIODevice::WriteOnly|QIODevice::NewOnly));
            QVERIFY(pass.setPermissions(QFile::ReadOwner|QFile::WriteOwner));pass.write(request.value(role+"Passphrase").toString().toUtf8());pass.close();
            const auto bytes=QJsonDocument(QJsonObject{{"schema","monzero-private-ltc-peer-v2"},{"mode","listen"},
                {"address","127.0.0.1"},{"port",1},{"peerName","localhost"},
                {"peerCertificateSha256",QString::fromLatin1(certs.at(1-index).digest(QCryptographicHash::Sha256).toHex())},
                {"certificateFile",certificate},{"privateKeyFile",key},{"caFile",ca},
                {"identityFile",request.value(role+"Identity")},{"passphraseFile",passPath},
                {"settlementConfigFile",request.value(role+"SettlementConfig")}}).toJson(QJsonDocument::Compact);
            QFile file(peerPath);QVERIFY(file.open(QIODevice::WriteOnly|QIODevice::NewOnly));
            QVERIFY(file.setPermissions(QFile::ReadOwner|QFile::WriteOwner));QCOMPARE(file.write(bytes),qint64(bytes.size()));file.close();
            DexEngine deferred;LitecoinPeerStartup startup(deferred);
            QVERIFY(startup.configure(peerPath,request.value(role+"Config").toString()));
            QVERIFY(deferred.litecoinNegotiationStatus().value("settlementConfigured").toBool());
            QVERIFY(!deferred.litecoinNegotiationStatus().value("transportAuthenticated").toBool());
            QVERIFY(!deferred.startLitecoinRedemption(""));
        }
        auto retained=[&]() {QMap<QString,QByteArray> result;
            for (const auto role:{"alice","bob"}) {
                QFile config(request.value(QString(role)+"Config").toString());if (!config.open(QIODevice::ReadOnly)) return QMap<QString,QByteArray>{};
                const auto c=QJsonDocument::fromJson(config.readAll()).object();
                for (const auto field:{"metadataDirectory","snapshotDirectory"}) {
                    QDir dir(c.value(field).toString());for (const auto &name:dir.entryList(QDir::Files|QDir::Hidden|QDir::NoDotAndDotDot)) {
                        QFile file(dir.filePath(name));if (!file.open(QIODevice::ReadOnly)) return QMap<QString,QByteArray>{};
                        result.insert(file.fileName(),file.readAll());
                    }
                }
            }
            if (!reservationConfig.isEmpty()) {
                QFile wrapper(reservationConfig);if (!wrapper.open(QIODevice::ReadOnly)) return QMap<QString,QByteArray>{};
                const auto w=QJsonDocument::fromJson(wrapper.readAll()).object();
                QFile rpc(w.value("rpcFile").toString());if (!rpc.open(QIODevice::ReadOnly)) return QMap<QString,QByteArray>{};
                QDir dir(QJsonDocument::fromJson(rpc.readAll()).object().value("reservationDirectory").toString());
                for (const auto &name:dir.entryList(QDir::Files|QDir::Hidden|QDir::NoDotAndDotDot)) {
                    QFile file(dir.filePath(name));if (!file.open(QIODevice::ReadOnly)) return QMap<QString,QByteArray>{};
                    result.insert(file.fileName(),file.readAll());
                }
            }
            return result;};
        QMap<QString,QByteArray> saved;
        for (int round=0;round<3;++round) {
            const auto before=retained();QVERIFY(!before.isEmpty());
            LitecoinNegotiationSession alice,bob;DexEngine aliceEngine,bobEngine;
            QVERIFY(alice.configure(request.value("aliceConfig").toString(),request.value("aliceIdentity").toString(),request.value("alicePassphrase").toString().toUtf8()));
            QVERIFY(bob.configure(request.value("bobConfig").toString(),request.value("bobIdentity").toString(),request.value("bobPassphrase").toString().toUtf8()));
            if (settlement) {
                QVERIFY(!bob.configureSettlement(request.value("aliceSettlementConfig").toString()));
                QVERIFY(alice.configureSettlement(request.value("aliceSettlementConfig").toString()));
                QVERIFY(bob.configureSettlement(request.value("bobSettlementConfig").toString()));
                QVERIFY(!bob.startRedemption(QString(64,'0')));
            }
            if (!reservationConfig.isEmpty()) {
                QVERIFY(!aliceEngine.configureLitecoinReservation(reservationConfig,request.value("aliceConfig").toString()));
                QVERIFY(bobEngine.configureLitecoinReservation(reservationConfig,request.value("bobConfig").toString()));
                QVERIFY(!bobEngine.prepareLitecoinReservation());
            }
            QVERIFY(aliceEngine.attachLitecoinNegotiation(&alice));QVERIFY(bobEngine.attachLitecoinNegotiation(&bob));
            PrivateQuoteServer server(configuration(0),certs.at(1).digest(QCryptographicHash::Sha256),nullptr,PrivateQuoteChannel::Profile::LitecoinNegotiation);
            connect(&server,&PrivateQuoteServer::authenticated,&alice,[&alice](PrivateQuoteChannel *channel) {
                QVERIFY(alice.attach(*channel));QVERIFY(alice.start());
            });
            QVERIFY(server.start(QHostAddress::LocalHost,0));
            PrivateQuoteChannel client(configuration(1),round==0?QByteArray(32,'x'):certs.at(0).digest(QCryptographicHash::Sha256),nullptr,PrivateQuoteChannel::Profile::LitecoinNegotiation);
            QVERIFY(!bobEngine.startLitecoinRecovery(recoveryPsbt));
            QVERIFY(bob.attach(client));QVERIFY(bob.start());
            QVERIFY(client.connectToPeer("127.0.0.1",server.serverPort(),"localhost"));
            if (round==0) {
                QTRY_COMPARE_WITH_TIMEOUT(bob.status().value("state").toString(),QString("unknown"),20000);
                QCOMPARE(retained(),before);server.stop();continue;
            }
            QTRY_VERIFY_WITH_TIMEOUT((alice.status().value("complete").toBool() && bob.status().value("complete").toBool())
                || alice.status().value("state").toString()=="unknown" || bob.status().value("state").toString()=="unknown",300000);
            QVERIFY2(alice.status().value("complete").toBool(),qPrintable(alice.status().value("state").toString()));
            QVERIFY2(bob.status().value("complete").toBool(),qPrintable(bob.status().value("state").toString()));
            for (const auto *engine:{&aliceEngine,&bobEngine}) {
                const auto status=engine->litecoinNegotiationStatus();
                QVERIFY(status.value("keysReady").toBool());QVERIFY(status.value("peerAcknowledged").toBool());
                QVERIFY(status.value("transportAuthenticated").toBool());QVERIFY(!status.value("executable").toBool());
            }
            if (!recoveryPsbt.isEmpty() || !reservationConfig.isEmpty()) {
                QVERIFY(!aliceEngine.startLitecoinRecovery(recoveryPsbt));
                QVERIFY(!bobEngine.startLitecoinRecovery("not-a-psbt"));
                if (reservationConfig.isEmpty()) {
                    QVERIFY(bobEngine.startLitecoinRecovery(recoveryPsbt));
                    QVERIFY(!bobEngine.startLitecoinRecovery(recoveryPsbt));
                } else {
                    if (round==1) {
                        QFile config(reservationConfig);QVERIFY(config.open(QIODevice::ReadOnly));const auto original=config.readAll();config.close();
                        QVERIFY(config.open(QIODevice::WriteOnly|QIODevice::Truncate));QCOMPARE(config.write(original+" "),qint64(original.size()+1));config.close();
                        QVERIFY(!bobEngine.prepareLitecoinReservation());
                        QCOMPARE(bobEngine.litecoinReservationStatus().value("state").toString(),QString("unknown"));
                        QCOMPARE(retained(),before);
                        QVERIFY(config.open(QIODevice::WriteOnly|QIODevice::Truncate));QCOMPARE(config.write(original),qint64(original.size()));config.close();
                    }
                    QVERIFY(bobEngine.prepareLitecoinReservation());QVERIFY(!bobEngine.prepareLitecoinReservation());
                }
                QTRY_VERIFY_WITH_TIMEOUT((alice.status().value("recoveryComplete").toBool() && bob.status().value("recoveryComplete").toBool())
                    || alice.status().value("state").toString()=="unknown" || bob.status().value("state").toString()=="unknown",300000);
                QVERIFY2(alice.status().value("recoveryComplete").toBool(),qPrintable(alice.status().value("recoveryState").toString()));
                QVERIFY2(bob.status().value("recoveryComplete").toBool(),qPrintable(bob.status().value("recoveryState").toString()));
                if (!reservationConfig.isEmpty()) {
                    const auto reservation=bobEngine.litecoinReservationStatus();
                    QCOMPARE(reservation.value("state").toString(),QString("reserved"));
                    QVERIFY(!reservation.value("review").toMap().contains("psbt"));
                    QVERIFY(!reservation.value("canPrepare").toBool());
                }
                for (const auto *session:{&alice,&bob}) {
                    const auto status=session->status();
                    QVERIFY(!status.contains("frameHex") && !status.contains("psbt") && !status.contains("signatureHex"));
                    QVERIFY(!status.value("executable").toBool());
                }
            }
            if (settlement) {
                QVERIFY(!bobEngine.startLitecoinRedemption(""));
                QVERIFY(!aliceEngine.startLitecoinRedemption(QString(64,'0')));
                QVERIFY(aliceEngine.startLitecoinRedemption(""));QVERIFY(!aliceEngine.startLitecoinRedemption(""));
                QTRY_VERIFY_WITH_TIMEOUT((bob.status().value("canReleaseRedemption").toBool()
                    && alice.status().value("settlementState").toString()=="waiting-for-redemption")
                    || bob.status().value("state").toString()=="unknown" || alice.status().value("state").toString()=="unknown",300000);
                QVERIFY2(bob.status().value("canReleaseRedemption").toBool(),qPrintable(bob.status().value("settlementState").toString()));
                const auto funding=bob.status().value("nativeFundingTxid").toString();QCOMPARE(funding.size(),64);
                QCOMPARE(funding,alice.status().value("nativeFundingTxid").toString());
                QVERIFY(!bobEngine.startLitecoinRedemption(QString(64,'0')));
                QVERIFY(!bob.status().value("settlementComplete").toBool());
                const auto beforeApproval=retained();
                if (round==1) for (auto it=beforeApproval.cbegin();it!=beforeApproval.cend();++it)
                    QVERIFY(!it.key().endsWith(".ltc-redeem-outgoing") && !it.key().endsWith(".ltc-redeem-completed") && !it.key().endsWith(".ltc-redeem-unsigned"));
                QTest::qWait(100);QCOMPARE(retained(),beforeApproval);
                QVERIFY(bobEngine.startLitecoinRedemption(funding));QVERIFY(!bobEngine.startLitecoinRedemption(funding));
                QTRY_VERIFY_WITH_TIMEOUT((alice.status().value("settlementComplete").toBool() && bob.status().value("settlementComplete").toBool())
                    || alice.status().value("state").toString()=="unknown" || bob.status().value("state").toString()=="unknown",300000);
                QVERIFY2(alice.status().value("settlementComplete").toBool(),qPrintable(alice.status().value("settlementState").toString()));
                QVERIFY2(bob.status().value("settlementComplete").toBool(),qPrintable(bob.status().value("settlementState").toString()));
                QCOMPARE(alice.status().value("redemptionTxid"),bob.status().value("redemptionTxid"));
                for (const auto *session:{&alice,&bob}) {
                    const auto status=session->status();
                    QVERIFY(!status.contains("proofHex") && !status.contains("frameHex") && !status.contains("signatureHex"));
                    QVERIFY(!status.value("executable").toBool());
                }
            }
            if (round==1) saved=retained();else QCOMPARE(retained(),saved);
            if (round==2 && (!recoveryPsbt.isEmpty() || !reservationConfig.isEmpty())) {
                // A wrong delivery acknowledgement must not claim completion,
                // even after valid signatures were durably accepted.
                const auto beforeInvalid=retained();
                const auto status=bob.status();
                const auto bad=QJsonDocument(QJsonObject{{"schema","monzero-ltc-private-negotiation-v1"},
                    {"kind",settlement?"settlement-proof-ack":"recovery-ack"},{"tradeId",status.value("tradeId").toString()},
                    {"quoteCommitment",status.value("quoteCommitment").toString()},{"digest",QString(64,'0')}}).toJson(QJsonDocument::Compact);
                QVERIFY(client.send(bad));
                QTRY_COMPARE_WITH_TIMEOUT(alice.status().value("recoveryState").toString(),QString("unknown"),10000);
                QVERIFY(!alice.status().value("recoveryComplete").toBool());
                if (settlement) QCOMPARE(alice.status().value("settlementState").toString(),QString("unknown"));
                QCOMPARE(retained(),beforeInvalid);
            }
            client.close();server.stop();
        }
        QFile result(QString::fromLocal8Bit(qgetenv("MONZERO_LTC_SESSION_RESULT")));
        QVERIFY(result.open(QIODevice::WriteOnly|QIODevice::NewOnly));QVERIFY(result.setPermissions(QFile::ReadOwner|QFile::WriteOwner));
        const auto bytes=QJsonDocument(QJsonObject{{"schema","monzero-ltc-session-fixture-v1"},{"mutualTlsVerified",true},
            {"wrongPinRejected",true},{"restartRedeliveryVerified",true},{"redemptionSessionVerified",settlement},{"executable",false}}).toJson(QJsonDocument::Compact);
        QCOMPARE(result.write(bytes),qint64(bytes.size()));
    }
    void litecoinRecoverySignatureUsesDistinctDomainAndBound() {
        OfferIdentity identity;
        const auto frame=QByteArray("fixture");
        const auto signature=identity.signLitecoinRecovery(frame);
        QCOMPARE(signature.size(),64);
        auto expected=QByteArray("monzero-ltc-xmz-recovery-v1");
        expected.append('\0');expected.append(QByteArray::fromHex("0000000000000007"));expected.append(frame);
        const auto key=identity.publicKey();
        QCOMPARE(crypto_sign_verify_detached(reinterpret_cast<const unsigned char *>(signature.constData()),
            reinterpret_cast<const unsigned char *>(expected.constData()),expected.size(),
            reinterpret_cast<const unsigned char *>(key.constData())),0);
        QVERIFY(!OfferIdentity::verify(frame,"monzero-ltc-xmz-recovery-v1",key,signature));
        QVERIFY(!OfferIdentity::verify(frame,"monzero-ltc-xmz-key-exchange-v1",identity.publicKey(),signature));
        QVERIFY(identity.signLitecoinRecovery({}).isEmpty());
        QCOMPARE(identity.signLitecoinRecovery(QByteArray(16384,'x')).size(),64);
        QVERIFY(identity.signLitecoinRecovery(QByteArray(16385,'x')).isEmpty());
    }
    void litecoinRedeemSignatureUsesDistinctDomainAndBound() {
        OfferIdentity identity;
        const auto frame=QByteArray("fixture");
        const auto signature=identity.signLitecoinRedeem(frame);
        QCOMPARE(signature.size(),64);
        auto expected=QByteArray("monzero-ltc-xmz-redeem-v1");
        expected.append('\0');expected.append(QByteArray::fromHex("0000000000000007"));expected.append(frame);
        const auto key=identity.publicKey();
        QCOMPARE(crypto_sign_verify_detached(reinterpret_cast<const unsigned char *>(signature.constData()),
            reinterpret_cast<const unsigned char *>(expected.constData()),expected.size(),
            reinterpret_cast<const unsigned char *>(key.constData())),0);
        QVERIFY(!OfferIdentity::verify(frame,"monzero-ltc-xmz-redeem-v1",key,signature));
        QVERIFY(!OfferIdentity::verify(frame,"monzero-ltc-xmz-key-exchange-v1",identity.publicKey(),signature));
        QVERIFY(signature!=identity.signLitecoinRecovery(frame));
        QVERIFY(identity.signLitecoinRedeem({}).isEmpty());
        QCOMPARE(identity.signLitecoinRedeem(QByteArray(16384,'x')).size(),64);
        QVERIFY(identity.signLitecoinRedeem(QByteArray(16385,'x')).isEmpty());
    }
    void bchSuccessSignatureMatchesControllerFramingAndBound() {
        OfferIdentity identity;
        const QByteArray frame("fixture"),expected("MONZERO-DEX-OFFER-V1\n30:monzero-bch-success-adaptor-v17:fixture");
        const auto signature=identity.signBchSuccess(frame),key=identity.publicKey();
        QCOMPARE(signature.size(),64);
        QCOMPARE(crypto_sign_verify_detached(reinterpret_cast<const unsigned char *>(signature.constData()),
            reinterpret_cast<const unsigned char *>(expected.constData()),expected.size(),
            reinterpret_cast<const unsigned char *>(key.constData())),0);
        QVERIFY(OfferIdentity::verify(frame,"monzero-bch-success-adaptor-v1",key,signature));
        QVERIFY(!OfferIdentity::verify(frame,"monzero-ltc-xmz-key-exchange-v1",key,signature));
        QVERIFY(!OfferIdentity::verify(frame,"monzero-bch-native-proof-v1",key,signature));
        QVERIFY(!OfferIdentity::verify("changed","monzero-bch-success-adaptor-v1",key,signature));
        QVERIFY(signature!=identity.signLitecoinRedeem(frame));QVERIFY(signature!=identity.signLitecoinRecovery(frame));
        QVERIFY(identity.signBchSuccess({}).isEmpty());
        QCOMPARE(identity.signBchSuccess(QByteArray(8192,'x')).size(),64);
        QVERIFY(identity.signBchSuccess(QByteArray(8193,'x')).isEmpty());
        const auto binary=QByteArray::fromHex("00ff3a0a80");
        QVERIFY(OfferIdentity::verify(binary,"monzero-bch-success-adaptor-v1",key,identity.signBchSuccess(binary)));
    }
    void actualLitecoinOutgoingSignature() {
        const auto fixture=QString::fromLocal8Bit(qgetenv("MONZERO_LTC_SIGN_FIXTURE"));
        if (fixture.isEmpty()) QSKIP("Requires an owned isolated outgoing-signature fixture");
        QFile file(fixture);QVERIFY(file.open(QIODevice::ReadOnly));
        const auto request=QJsonDocument::fromJson(file.read(402049)).object();file.close();
        const auto frame=QByteArray::fromHex(request.value("frameHex").toString().toLatin1());
        QVERIFY(!frame.isEmpty() && frame.size()<=200000);
        auto password=request.value("passphrase").toString().toUtf8();
        OfferIdentityStore store(request.value("identityFile").toString(),password,OfferIdentityStore::Mode::OpenExisting);
        sodium_memzero(password.data(),password.size());QVERIFY(store.ready());
        QCOMPARE(store.identity()->publicKey().toHex(),request.value("publicKey").toString().toLatin1());
        const auto protocol=request.value("protocol").toString();
        QVERIFY(protocol.isEmpty() || protocol=="recovery" || protocol=="redeem");
        const auto signature=protocol=="redeem"?store.identity()->signLitecoinRedeem(frame)
            :protocol=="recovery"?store.identity()->signLitecoinRecovery(frame)
            :store.identity()->signLitecoinNegotiation(frame);QCOMPARE(signature.size(),64);
        QFile result(QString::fromLocal8Bit(qgetenv("MONZERO_LTC_SIGN_RESULT")));
        QVERIFY(result.open(QIODevice::WriteOnly|QIODevice::NewOnly));
        QVERIFY(result.setPermissions(QFile::ReadOwner|QFile::WriteOwner));
        QCOMPARE(result.write(signature.toHex()),qint64(128));result.close();
    }
    void actualLitecoinStartup() {
        const auto config=QString::fromLocal8Bit(qgetenv("MONZERO_LTC_START_FIXTURE"));
        if (config.isEmpty()) QSKIP("Requires an owned isolated signed-quote startup fixture");
        LitecoinJournalJob job;QVERIFY(job.configure(config));
        QVERIFY(!job.submitStart(QString(64,'0')));QVERIFY(job.reviewStart());
        QTRY_VERIFY_WITH_TIMEOUT(!job.status().value("busy").toBool(),180000);
        QCOMPARE(job.status().value("startState").toString(),QString("reviewed"));
        const auto review=job.status().value("startReview").toMap();
        const auto commitment=review.value("commitment").toString();
        QVERIFY(job.status().value("startSubmissionAvailable").toBool());
        QVERIFY(!job.submitStart(QString(64,'0')));QVERIFY(!job.submitFunding(commitment));
        QVERIFY(!job.submitPayout(commitment));QVERIFY(!job.submitRefund(commitment));
        QVERIFY(job.submitStart(commitment));QVERIFY(!job.submitStart(commitment));
        QTRY_VERIFY_WITH_TIMEOUT(!job.status().value("busy").toBool(),180000);
        QCOMPARE(job.status().value("startState").toString(),QString("saved"));
        QVERIFY(job.status().value("valid").toBool());QVERIFY(!job.reviewStart());
        QVERIFY(!job.status().value("startSubmissionAvailable").toBool());
        const auto snapshot=job.status().value("snapshot").toMap();
        QVERIFY(!snapshot.value("keysReady").toBool());
        QVERIFY(!snapshot.value("nativeFunding").toMap().value("prepared").toBool());
        LitecoinJournalJob resumed;QVERIFY(resumed.configure(config));QVERIFY(resumed.refresh());
        QTRY_VERIFY_WITH_TIMEOUT(!resumed.status().value("busy").toBool(),180000);
        QCOMPARE(resumed.status().value("startState").toString(),QString("saved"));
        QVERIFY(!resumed.reviewStart());QVERIFY(!resumed.submitStart(commitment));
        QCOMPARE(resumed.status().value("snapshot").toMap(),snapshot);
        const auto resultPath=QString::fromLocal8Bit(qgetenv("MONZERO_LTC_START_RESULT"));
        QVERIFY(!resultPath.isEmpty());QFile result(resultPath);QVERIFY(result.open(QIODevice::WriteOnly|QIODevice::NewOnly));
        QVERIFY(result.setPermissions(QFile::ReadOwner|QFile::WriteOwner));
        const auto bytes=QJsonDocument(QJsonObject{{"review",QJsonObject{{"details",QJsonObject::fromVariantMap(review.value("details").toMap())},
            {"commitment",commitment}}},{"snapshot",QJsonObject::fromVariantMap(snapshot)}}).toJson(QJsonDocument::Compact);
        QCOMPARE(result.write(bytes),qint64(bytes.size()));result.close();
    }
    void actualLitecoinJournalHelper() {
        const auto config=QString::fromLocal8Bit(qgetenv("MONZERO_LTC_JOURNAL_FIXTURE"));
        if (config.isEmpty()) QSKIP("Requires an owned isolated paired-chain journal fixture");
        LitecoinJournalJob job;
        QVERIFY(job.configure(config));QVERIFY(job.refresh());
        QTRY_VERIFY_WITH_TIMEOUT(!job.status().value("busy").toBool(),180000);
        QVERIFY(job.status().value("valid").toBool());
        QVERIFY(!job.status().value("executable").toBool());
        const auto snapshot=job.status().value("snapshot").toMap();
        QVERIFY(snapshot.value("journalValidated").toBool());
        QVERIFY(!snapshot.value("chainObserved").toBool());
        QCOMPARE(snapshot.value("role").toString(),QString("native-funder"));
        const auto refund=snapshot.value("nativeRefundPayout").toMap();
        QVERIFY(refund.value("prepared").toBool());QVERIFY(refund.value("attempted").toBool());
        QVERIFY(refund.value("acknowledged").toBool());
        QVERIFY(job.reviewRefund(true));
        QTRY_VERIFY_WITH_TIMEOUT(!job.status().value("busy").toBool(),180000);
        QVERIFY(job.status().value("valid").toBool());
        const auto review=job.status().value("refundReview").toMap();
        QCOMPARE(review.value("details").toMap().value("destination"),snapshot.value("xmzRefund"));
        QCOMPARE(review.value("details").toMap().value("action").toString(),QString("retransmit"));
        QVERIFY(!review.value("commitment").toString().isEmpty());
        QVERIFY(!job.status().value("refundSubmissionAvailable").toBool());
        QVERIFY(!job.submitRefund(review.value("commitment").toString()));
    }
    void actualLitecoinFundingReview() {
        const auto config=QString::fromLocal8Bit(qgetenv("MONZERO_LTC_FUNDING_REVIEW_FIXTURE"));
        if (config.isEmpty()) QSKIP("Requires an owned isolated native-funding fixture");
        LitecoinJournalJob job;QVERIFY(job.configure(config));QVERIFY(job.refresh());
        QTRY_VERIFY_WITH_TIMEOUT(!job.status().value("busy").toBool(),180000);
        QVERIFY(job.status().value("valid").toBool());QVERIFY(job.reviewFunding(true));
        QTRY_VERIFY_WITH_TIMEOUT(!job.status().value("busy").toBool(),180000);
        QVERIFY(job.status().value("valid").toBool());
        const auto review=job.status().value("fundingReview").toMap();
        const auto details=review.value("details").toMap();
        const auto snapshot=job.status().value("snapshot").toMap();
        QCOMPARE(details.value("amountAtoms"),snapshot.value("xmzAtoms"));
        QCOMPARE(details.value("ltcAtoms"),snapshot.value("ltcAtoms"));
        QCOMPARE(details.value("safetyBlocks").toString(),QString("2"));
        QCOMPARE(details.value("action").toString(),QString("retransmit"));
        QVERIFY(!review.value("commitment").toString().isEmpty());
        QVERIFY(!review.value("expiresAtUtc").toString().isEmpty());
        QVERIFY(job.status().value("refundReview").toMap().isEmpty());
        QVERIFY(!job.submitRefund(review.value("commitment").toString()));
        QVERIFY(!job.submitPayout(review.value("commitment").toString()));
        QVERIFY(!job.status().value("executable").toBool());
    }
    void actualLitecoinFundingPreparation() {
        const auto config=QString::fromLocal8Bit(qgetenv("MONZERO_LTC_FUNDING_PREPARE_FIXTURE"));
        if (config.isEmpty()) QSKIP("Requires isolated native-funding preparation fixture");
        LitecoinJournalJob job;QVERIFY(job.configure(config));QVERIFY(!job.prepareFunding());
        QVERIFY(job.refresh());QTRY_VERIFY_WITH_TIMEOUT(!job.status().value("busy").toBool(),180000);
        QVERIFY(job.status().value("fundingPreparationAvailable").toBool());
        QVERIFY(job.prepareFunding());QVERIFY(!job.prepareFunding());QVERIFY(!job.submitFunding(QString(64,'0')));
        QTRY_VERIFY_WITH_TIMEOUT(!job.status().value("busy").toBool(),300000);
        QVERIFY(job.status().value("valid").toBool());
        QCOMPARE(job.status().value("fundingPreparationState").toString(),QString("prepared"));
        const auto review=job.status().value("fundingReview").toMap();
        QVERIFY(!review.value("commitment").toString().isEmpty());
        QVERIFY(!review.value("amounts").toMap().isEmpty());
        const auto snapshot=job.status().value("snapshot").toMap();
        QVERIFY(!snapshot.value("nativeFunding").toMap().value("attempted").toBool());
        QVERIFY(!job.prepareFunding());
        LitecoinJournalJob resumed;QVERIFY(resumed.configure(config));QVERIFY(resumed.refresh());
        QTRY_VERIFY_WITH_TIMEOUT(!resumed.status().value("busy").toBool(),180000);
        QVERIFY(!resumed.prepareFunding());QVERIFY(resumed.reviewFunding(false));
        QTRY_VERIFY_WITH_TIMEOUT(!resumed.status().value("busy").toBool(),180000);
        QCOMPARE(resumed.status().value("fundingReview").toMap(),review);
        QFile output(QString::fromLocal8Bit(qgetenv("MONZERO_LTC_FUNDING_PREPARE_RESULT")));
        QVERIFY(output.open(QIODevice::WriteOnly|QIODevice::NewOnly));
        QVERIFY(output.setPermissions(QFileDevice::ReadOwner|QFileDevice::WriteOwner));
        const auto bytes=QJsonDocument(QJsonObject{{"snapshot",QJsonObject::fromVariantMap(snapshot)},
            {"review",QJsonObject{{"details",QJsonObject::fromVariantMap(review.value("details").toMap())},
                {"commitment",review.value("commitment").toString()}}}}).toJson(QJsonDocument::Compact);
        QCOMPARE(output.write(bytes),qint64(bytes.size()));
    }
    void litecoinRedemptionRejectsMalformedResponsesAndChangedSources() {
        const auto trade=QUuid::createUuid().toString(QUuid::WithoutBraces);
        const QJsonObject payment{{"prepared",true},{"attempted",true},{"acknowledged",true}},
            retained{{"prepared",true},{"attempted",false},{"acknowledged",false}},recovery{{"attempted",false},{"acknowledged",false}};
        const QJsonObject snapshot{{"schema","monzero-ltc-journal-status-v1"},{"tradeId",trade},{"quoteCommitment",QString(64,'a')},
            {"role","native-funder"},{"ltcNetwork","ltc-regtest"},{"xmzGenesis",QString(64,'b')},{"ltcAtoms","100"},{"xmzAtoms","200"},
            {"ltcPayout","rltc1q"+QString(38,'q')},{"ltcRefund","fixture-refund"},{"xmzPayout","fixture-payout"},{"xmzRefund","fixture-refund"},
            {"keysReady",true},{"recoveryIntentRetained",true},{"nativeClaimRetained",false},{"nativeRefundRetained",false},
            {"journalValidated",true},{"chainObserved",false},{"executable",false},{"nativeFunding",payment},{"litecoinRedemption",retained},
            {"nativePayout",retained},{"nativeRefundPayout",retained},{"litecoinRecovery",QJsonObject{{"cancel",recovery},{"punish",recovery}}}};
        // Synthetic responses exercise the launcher boundary, not chain evidence.
        for (int testCase=0;testCase<20;++testCase) {
            QTemporaryDir dir;QVERIFY(dir.isValid());
            const auto program=dir.path()+"/helper",rpcPath=dir.path()+"/rpc.json",path=dir.path()+"/config.json";
            QByteArray script="#!/usr/bin/python3\nimport json,sys,base64,hashlib\nr=json.load(sys.stdin)\ns=json.loads(base64.b64decode('"
                +QJsonDocument(snapshot).toJson(QJsonDocument::Compact).toBase64()+"'))\n";
            script+="d={'schema':'monzero-ltc-redemption-review-v1','tradeId':s['tradeId'],'quoteCommitment':s['quoteCommitment'],'journalCommitment':'c'*64,'completedCommitment':'d'*64,'transactionCommitment':'e'*64,'dispatchCommitment':None,'action':'send','txid':'f'*64,'wtxid':'1'*64,'inputTxid':'2'*64,'inputVout':'0','sequence':'0','destination':s['ltcPayout'],'inputAtoms':'100','amountAtoms':'99','feeAtoms':'1','chainObserved':False}\n";
            if (testCase==1) script+="d['amountAtoms']='98'\n";
            if (testCase==2) script+="d['destination']='rltc1q'+'p'*38\n";
            if (testCase==3) script+="d['quoteCommitment']='0'*64\n";
            if (testCase==4) script+="d['txid']='F'*64\n";
            if (testCase==5) script+="d['feeAtoms']='18446744073709551616'\n";
            if (testCase==7) script+="d['privateKey']='unexpected'\n";
            if (testCase==8) script+="s['litecoinRedemption']['attempted']=True\n";
            if (testCase==9) script+="d['chainObserved']=True\n";
            if (testCase==12) script+="s['xmzGenesis']='0'*64\n";
            script+="c=hashlib.sha256(b'MONZERO-LTC-REDEMPTION-APPROVAL-V1\\0'+json.dumps(d,sort_keys=True,separators=(',',':')).encode()).hexdigest()\n";
            if (testCase==6) script+="c='0'*64\n";
            script+="response={'schema':'monzero-ltc-redemption-review-response-v1','requestId':r['requestId'],'snapshot':s,'review':{'details':d,'commitment':c}}\n";
            if (testCase==10) script+="response['requestId']='wrong-request'\n";
            if (testCase==11) script+="response['extra']=True\n";
            script+="if r['schema']=='monzero-ltc-redemption-check-request-v1':\n response.pop('review');response['schema']='monzero-ltc-redemption-check-response-v1'\n response['observation']={'schema':'monzero-ltc-redemption-confirmation-v1','tradeId':s['tradeId'],'quoteCommitment':s['quoteCommitment'],'txid':'f'*64,'wtxid':'1'*64,'block':'2'*64,'tip':'3'*64,'confirmations':'2','requiredConfirmations':'2','chainObserved':True}\n";
            if (testCase==14) script+=" response['observation']['confirmations']='1'\n";
            if (testCase==15) script+=" response['observation']['requiredConfirmations']='1'\n";
            if (testCase==16) script+=" response['observation']['confirmations']='02'\n";
            if (testCase==17) script+=" response['observation']['block']='not-a-block'\n";
            if (testCase==18) script+=" response['observation']['chainObserved']=False\n";
            if (testCase==19) script+=" response['observation']['extra']=True\n";
            script+="sys.stdout.write(json.dumps(response,sort_keys=True,separators=(',',':')))\n";
            QFile helper(program);QVERIFY(helper.open(QIODevice::WriteOnly));QCOMPARE(helper.write(script),qint64(script.size()));helper.close();
            QVERIFY(helper.setPermissions(QFile::ReadOwner|QFile::WriteOwner|QFile::ExeOwner));
            QFile rpcFile(rpcPath);QVERIFY(rpcFile.open(QIODevice::WriteOnly));QCOMPARE(rpcFile.write("{}"),qint64(2));rpcFile.close();
            QVERIFY(rpcFile.setPermissions(QFile::ReadOwner|QFile::WriteOwner));
            const auto digest=QString::fromLatin1(QCryptographicHash::hash(script,QCryptographicHash::Sha256).toHex());
            const auto bytes=QJsonDocument(QJsonObject{{"schema","monzero-private-ltc-journal-v4"},{"fundingRpcFile",rpcPath},
                {"helper",program},{"helperDigest",digest},{"tradeId",trade},{"role","native-funder"},
                {"metadataDirectory",dir.path()},{"snapshotDirectory",dir.path()},{"pins",QJsonArray{}},
                {"policy",QJsonObject{{"ltc_network","ltc-regtest"},{"xmz_confirmations",10},{"ltc_confirmations",2},{"xmz_genesis",QString(64,'b')}}}}).toJson(QJsonDocument::Compact);
            QFile config(path);QVERIFY(config.open(QIODevice::WriteOnly));QCOMPARE(config.write(bytes),qint64(bytes.size()));config.close();
            QVERIFY(config.setPermissions(QFile::ReadOwner|QFile::WriteOwner));
            DexEngine engine;QVERIFY(engine.configureLitecoinJournal(path));
            QVERIFY(!engine.submitLitecoinRedemptionTransaction(QString(64,'0')));
            if (testCase<13) {
                QVERIFY(engine.reviewLitecoinRedemptionTransaction());
                QTRY_VERIFY_WITH_TIMEOUT(!engine.litecoinRedemptionStatus().value("busy").toBool(),10000);
                QCOMPARE(engine.litecoinRedemptionStatus().value("state").toString(),testCase==0?QString("reviewed"):QString("unknown"));
                QCOMPARE(engine.litecoinRedemptionStatus().value("submissionAvailable").toBool(),testCase==0);
                if (testCase==0) {
                    const auto consent=engine.litecoinRedemptionStatus().value("review").toMap().value("commitment").toString();
                    QVERIFY(rpcFile.open(QIODevice::WriteOnly|QIODevice::Truncate));rpcFile.write("{\"changed\":true}");rpcFile.close();
                    QVERIFY(!engine.submitLitecoinRedemptionTransaction(consent));
                    QVERIFY(engine.litecoinRedemptionStatus().value("review").toMap().isEmpty());
                    QCOMPARE(engine.litecoinRedemptionStatus().value("state").toString(),QString("unknown"));
                }
            } else {
                QVERIFY(engine.checkLitecoinRedemptionTransaction());
                QTRY_VERIFY_WITH_TIMEOUT(!engine.litecoinRedemptionStatus().value("busy").toBool(),10000);
                QCOMPARE(engine.litecoinRedemptionStatus().value("checkState").toString(),testCase==13?QString("confirmed"):QString("unknown"));
                QCOMPARE(engine.litecoinRedemptionStatus().value("observation").toMap().isEmpty(),testCase!=13);
            }
        }
    }
    void actualLitecoinRedemptionTransaction() {
        const auto config=QString::fromLocal8Bit(qgetenv("MONZERO_LTC_REDEMPTION_CONFIG"));
        if (config.isEmpty()) QSKIP("Requires an owned completed Litecoin redemption fixture");
        const bool checking=qgetenv("MONZERO_LTC_REDEMPTION_OPERATION")=="check";
        const bool retry=qgetenv("MONZERO_LTC_REDEMPTION_RETRY")=="1",reject=qgetenv("MONZERO_LTC_REDEMPTION_REJECT")=="1";
        const auto txid=QString::fromLatin1(qgetenv("MONZERO_LTC_REDEMPTION_TXID"));
        const auto gate=QString::fromLocal8Bit(qgetenv("MONZERO_LTC_REDEMPTION_REORG_GATE"));
        DexEngine engine;QVERIFY(engine.configureLitecoinJournal(config));
        QVERIFY(engine.litecoinRedemptionStatus().value("configured").toBool());
        QVERIFY(!engine.submitLitecoinRedemptionTransaction(QString(64,'0')));
        if (checking) {
            QVERIFY(engine.checkLitecoinRedemptionTransaction());QVERIFY(!engine.checkLitecoinRedemptionTransaction());
            QTRY_VERIFY_WITH_TIMEOUT(!engine.litecoinRedemptionStatus().value("busy").toBool(),180000);
            const auto status=engine.litecoinRedemptionStatus(),observation=status.value("observation").toMap();
            QCOMPARE(status.value("checkState").toString(),reject?QString("unknown"):QString("confirmed"));
            if (reject) QVERIFY(observation.isEmpty());else {
                QCOMPARE(observation.value("txid").toString(),txid);
                QVERIFY(observation.value("confirmations").toString().toULongLong()>=observation.value("requiredConfirmations").toString().toULongLong());
            }
        } else {
            QVERIFY(engine.reviewLitecoinRedemptionTransaction());QVERIFY(!engine.reviewLitecoinRedemptionTransaction());
            QTRY_VERIFY_WITH_TIMEOUT(!engine.litecoinRedemptionStatus().value("busy").toBool(),180000);
            const auto review=engine.litecoinRedemptionStatus().value("review").toMap(),details=review.value("details").toMap();
            QVERIFY(!review.isEmpty());QCOMPARE(details.value("txid").toString(),txid);
            QCOMPARE(details.value("action").toString(),retry?QString("retransmit"):QString("send"));
            QVERIFY(!details.value("chainObserved").toBool());
            QVERIFY(!engine.submitLitecoinRedemptionTransaction(QString(64,'0')));
            const auto approval=review.value("commitment").toString();
            QVERIFY(engine.submitLitecoinRedemptionTransaction(approval));
            QVERIFY(!engine.submitLitecoinRedemptionTransaction(approval));
            QVERIFY(engine.litecoinRedemptionStatus().value("review").toMap().isEmpty());
            QTRY_VERIFY_WITH_TIMEOUT(!engine.litecoinRedemptionStatus().value("busy").toBool(),180000);
            const auto status=engine.litecoinRedemptionStatus();
            QCOMPARE(status.value("state").toString(),reject?QString("unknown"):retry?QString("mempool"):QString("acknowledged"));
            QVERIFY(!engine.submitLitecoinRedemptionTransaction(approval));
            if (!reject) QCOMPARE(status.value("submission").toMap().value("txid").toString(),txid);
        }
        QFile output(QString::fromLocal8Bit(qgetenv("MONZERO_LTC_REDEMPTION_RESULT")));QVERIFY(output.open(QIODevice::WriteOnly|QIODevice::NewOnly));
        QVERIFY(output.setPermissions(QFile::ReadOwner|QFile::WriteOwner));
        const auto bytes=QJsonDocument(QJsonObject::fromVariantMap(engine.litecoinRedemptionStatus())).toJson(QJsonDocument::Compact);
        QCOMPARE(output.write(bytes),qint64(bytes.size()));QVERIFY(output.flush());output.close();
        if (!gate.isEmpty()) {
            QVERIFY(checking && !reject);QTRY_VERIFY_WITH_TIMEOUT(QFile::exists(gate),180000);
            QVERIFY(engine.checkLitecoinRedemptionTransaction());
            QVERIFY(engine.litecoinRedemptionStatus().value("observation").toMap().isEmpty());
            QCOMPARE(engine.litecoinRedemptionStatus().value("checkState").toString(),QString("checking"));
            QTRY_VERIFY_WITH_TIMEOUT(!engine.litecoinRedemptionStatus().value("busy").toBool(),180000);
            QCOMPARE(engine.litecoinRedemptionStatus().value("checkState").toString(),QString("unknown"));
            QVERIFY(engine.litecoinRedemptionStatus().value("observation").toMap().isEmpty());
            QVERIFY(!engine.litecoinRedemptionStatus().value("submissionAvailable").toBool());
        }
    }
    void actualLitecoinRecoveryConfirmation() {
        const auto config=QString::fromLocal8Bit(qgetenv("MONZERO_LTC_RECOVERY_CHECK_CONFIG"));
        if (config.isEmpty()) QSKIP("Requires an owned Litecoin recovery confirmation fixture");
        const auto kind=QString::fromLatin1(qgetenv("MONZERO_LTC_RECOVERY_CHECK_KIND"));
        const auto gate=QString::fromLocal8Bit(qgetenv("MONZERO_LTC_RECOVERY_CHECK_REORG_GATE"));
        const bool reject=qgetenv("MONZERO_LTC_RECOVERY_CHECK_REJECT")=="1";
        DexEngine engine;QVERIFY(engine.configureLitecoinReservation(config,QString::fromLocal8Bit(qgetenv("MONZERO_LTC_RECOVERY_CHECK_JOURNAL"))));
        const bool native=engine.litecoinReservationStatus().value("role")=="native-funder";
        QVERIFY(!engine.checkLitecoinRecoverySpend(native?"refund":"punish"));
        QVERIFY(engine.checkLitecoinRecoverySpend(kind));QVERIFY(!engine.checkLitecoinRecoverySpend(kind));
        QTRY_VERIFY_WITH_TIMEOUT(!engine.litecoinReservationStatus().value("busy").toBool(),180000);
        const auto status=engine.litecoinReservationStatus(),observation=status.value("recoveryObservation").toMap();
        QCOMPARE(status.value("recoveryCheckState").toString(),reject?QString("unknown"):QString("confirmed"));
        if (reject) QVERIFY(observation.isEmpty());else {
            QCOMPARE(observation.value("operation").toString(),kind);
            QCOMPARE(observation.value("txid").toString(),QString::fromLatin1(qgetenv("MONZERO_LTC_RECOVERY_CHECK_TXID")));
            QVERIFY(observation.value("confirmations").toString().toULongLong()>=observation.value("requiredConfirmations").toString().toULongLong());
        }
        QVERIFY(!engine.submitLitecoinRecoverySpend(QString(64,'0')));
        QFile output(QString::fromLocal8Bit(qgetenv("MONZERO_LTC_RECOVERY_CHECK_RESULT")));QVERIFY(output.open(QIODevice::WriteOnly|QIODevice::NewOnly));
        QVERIFY(output.setPermissions(QFile::ReadOwner|QFile::WriteOwner));
        const auto bytes=QJsonDocument(QJsonObject::fromVariantMap(status)).toJson(QJsonDocument::Compact);
        QCOMPARE(output.write(bytes),qint64(bytes.size()));QVERIFY(output.flush());output.close();
        if (!gate.isEmpty()) {
            QVERIFY(!reject);QTRY_VERIFY_WITH_TIMEOUT(QFile::exists(gate),180000);
            QVERIFY(engine.checkLitecoinRecoverySpend(kind));
            QVERIFY(engine.litecoinReservationStatus().value("recoveryObservation").toMap().isEmpty());
            QCOMPARE(engine.litecoinReservationStatus().value("recoveryCheckState").toString(),QString("checking"));
            QTRY_VERIFY_WITH_TIMEOUT(!engine.litecoinReservationStatus().value("busy").toBool(),180000);
            QCOMPARE(engine.litecoinReservationStatus().value("recoveryCheckState").toString(),QString("unknown"));
            QVERIFY(engine.litecoinReservationStatus().value("recoveryObservation").toMap().isEmpty());
            QVERIFY(!engine.litecoinReservationStatus().value("recoverySubmissionAvailable").toBool());
        }
    }
    void actualLitecoinRecoverySpend() {
        const auto config=QString::fromLocal8Bit(qgetenv("MONZERO_LTC_RECOVERY_SPEND_CONFIG"));
        if (config.isEmpty()) QSKIP("Requires an owned Litecoin recovery transaction fixture");
        const auto kind=QString::fromLatin1(qgetenv("MONZERO_LTC_RECOVERY_SPEND_KIND"));
        const bool retry=qgetenv("MONZERO_LTC_RECOVERY_SPEND_RETRY")=="1",reject=qgetenv("MONZERO_LTC_RECOVERY_SPEND_REJECT")=="1";
        DexEngine engine;QVERIFY(engine.configureLitecoinReservation(config,QString::fromLocal8Bit(qgetenv("MONZERO_LTC_RECOVERY_SPEND_JOURNAL"))));
        const bool native=engine.litecoinReservationStatus().value("role")=="native-funder";
        QVERIFY(!engine.reviewLitecoinRecoverySpend(native?"refund":"punish"));QVERIFY(!engine.submitLitecoinRecoverySpend(QString(64,'0')));
        QVERIFY(engine.reviewLitecoinRecoverySpend(kind));
        QTRY_VERIFY_WITH_TIMEOUT(!engine.litecoinReservationStatus().value("busy").toBool(),180000);
        const auto review=engine.litecoinReservationStatus().value("recoveryReview").toMap();QVERIFY(!review.isEmpty());
        const auto details=review.value("details").toMap();QCOMPARE(details.value("operation").toString(),kind);
        QCOMPARE(details.value("action").toString(),retry?QString("retransmit"):QString("send"));
        QVERIFY(!engine.submitLitecoinLockFunding(review.value("commitment").toString()));
        QVERIFY(!engine.submitLitecoinRecoverySpend(QString(64,'0')));
        QVERIFY(engine.submitLitecoinRecoverySpend(review.value("commitment").toString()));
        QVERIFY(!engine.submitLitecoinRecoverySpend(review.value("commitment").toString()));
        QVERIFY(engine.litecoinReservationStatus().value("recoveryReview").toMap().isEmpty());
        QTRY_VERIFY_WITH_TIMEOUT(!engine.litecoinReservationStatus().value("busy").toBool(),180000);
        const auto status=engine.litecoinReservationStatus(),outcome=status.value("recoverySubmission").toMap();
        QCOMPARE(status.value("recoveryState").toString(),reject?QString("unknown"):retry?QString("mempool"):QString("acknowledged"));
        if (reject) QVERIFY(outcome.isEmpty());else QCOMPARE(outcome.value("txid"),details.value("txid"));
        QFile output(QString::fromLocal8Bit(qgetenv("MONZERO_LTC_RECOVERY_SPEND_RESULT")));QVERIFY(output.open(QIODevice::WriteOnly));
        QVERIFY(output.setPermissions(QFile::ReadOwner|QFile::WriteOwner));
        output.write(QJsonDocument(QJsonObject{{"review",QJsonObject::fromVariantMap(review)},{"outcome",QJsonObject::fromVariantMap(outcome)}}).toJson(QJsonDocument::Compact));
    }
    void actualLitecoinLockFunding() {
        const auto config=QString::fromLocal8Bit(qgetenv("MONZERO_LTC_LOCK_CONFIG"));
        if (config.isEmpty()) QSKIP("Requires an owned isolated Litecoin lock fixture");
        DexEngine engine;
        QVERIFY(engine.configureLitecoinReservation(config,QString::fromLocal8Bit(qgetenv("MONZERO_LTC_LOCK_JOURNAL"))));
        QVERIFY(!engine.submitLitecoinLockFunding(QString(64,'0')));
        QVERIFY(engine.reviewLitecoinLockFunding());
        QTRY_VERIFY_WITH_TIMEOUT(!engine.litecoinReservationStatus().value("busy").toBool(),180000);
        const auto review=engine.litecoinReservationStatus().value("fundingReview").toMap();
        QVERIFY2(!review.isEmpty(),qPrintable(engine.litecoinReservationStatus().value("fundingState").toString()));
        const bool retry=qgetenv("MONZERO_LTC_LOCK_RETRY")=="1";
        QCOMPARE(review.value("details").toMap().value("action").toString(),retry?QString("retransmit"):QString("send"));
        const auto token=review.value("commitment").toString();
        QVERIFY(!engine.submitLitecoinLockFunding(QString(64,'0')));
        QVERIFY(engine.submitLitecoinLockFunding(token));QVERIFY(!engine.submitLitecoinLockFunding(token));
        QVERIFY(engine.litecoinReservationStatus().value("fundingReview").toMap().isEmpty());
        QTRY_VERIFY_WITH_TIMEOUT(!engine.litecoinReservationStatus().value("busy").toBool(),180000);
        const auto outcome=engine.litecoinReservationStatus().value("fundingSubmission").toMap();
        QCOMPARE(outcome.value("state").toString(),retry?QString("observed"):QString("submitted"));
        if (retry) QCOMPARE(outcome.value("observationState").toString(),QString("mempool"));
        QCOMPARE(outcome.value("txid"),review.value("details").toMap().value("txid"));
        QVERIFY(!engine.submitLitecoinLockFunding(token));
        QFile output(QString::fromLocal8Bit(qgetenv("MONZERO_LTC_LOCK_RESULT")));QVERIFY(output.open(QIODevice::WriteOnly));
        QVERIFY(output.setPermissions(QFile::ReadOwner|QFile::WriteOwner));
        output.write(QJsonDocument(QJsonObject{{"review",QJsonObject::fromVariantMap(review)},{"outcome",QJsonObject::fromVariantMap(outcome)}}).toJson(QJsonDocument::Compact));
    }
    void litecoinIndexedSettlementConfigurationRejectsBlockOverrides() {
#ifdef Q_OS_LINUX
        for (const auto &purpose:QStringList{"payout","refund"}) {for (int testCase=0;testCase<5;++testCase) {
            QTemporaryDir dir;QVERIFY(dir.isValid());
            const auto write=[](const QString &path,const QByteArray &bytes,bool executable=false) {
                QFile file(path);if (!file.open(QIODevice::WriteOnly|QIODevice::NewOnly)) return false;
                if (file.write(bytes)!=bytes.size()) return false;file.close();
                return file.setPermissions(QFile::ReadOwner|QFile::WriteOwner|(executable?QFile::ExeOwner:QFile::Permissions{}));
            };
            const auto program=dir.path()+"/helper",rpcPath=dir.path()+"/rpc.json",configPath=dir.path()+"/journal.json";
            const QByteArray script("#!/bin/sh\nexit 1\n");QVERIFY(write(program,script,true));
            QJsonObject rpc{{"schema","monzero-private-ltc-"+purpose+"-rpc-v4"},{"ltcPort",1},{"ltcWallet","fixture"},
                {"ltcAnchor","fixture"},{"ltcCookieFile","/cookie"},{"nativeDaemonPort",2},{"nativeWalletPort",3},{"nativeLoginFile","/login"},
                {"preparationObserver",QJsonObject{{"walletPort",4},{"loginFile","/observer"}}},{"walletPasswordFile","/password"}};
            if (testCase==1) rpc.insert("ltcRedeemBlock",QString(64,'a'));
            if (testCase==2) rpc.insert("ltcRefundBlock",QJsonValue::Null);
            if (testCase==3) rpc.remove("preparationObserver");
            if (testCase==4) rpc.remove("walletPasswordFile");
            QVERIFY(write(rpcPath,QJsonDocument(rpc).toJson(QJsonDocument::Compact)));
            const QJsonObject config{{"schema",purpose=="payout"?"monzero-private-ltc-journal-v3":"monzero-private-ltc-journal-v2"},
                {purpose+"RpcFile",rpcPath},{"helper",program},{"helperDigest",QString::fromLatin1(QCryptographicHash::hash(script,QCryptographicHash::Sha256).toHex())},
                {"tradeId",QUuid::createUuid().toString(QUuid::WithoutBraces)},{"role",purpose=="payout"?"litecoin-funder":"native-funder"},
                {"metadataDirectory",dir.path()},{"snapshotDirectory",dir.path()},{"pins",QJsonArray{}},
                {"policy",QJsonObject{{"ltc_network","ltc-regtest"},{"xmz_confirmations",10}}}};
            QVERIFY(write(configPath,QJsonDocument(config).toJson(QJsonDocument::Compact)));
            LitecoinJournalJob job;QCOMPARE(job.configure(configPath),testCase==0);
            if (testCase==0) {
                QVERIFY(job.status().value("walletRecoveryConfigured").toBool());
                QVERIFY(job.status().value("paymentPreparationConfigured").toBool());
                QVERIFY(!job.status().value("walletRestoreAvailable").toBool());
                QVERIFY(!job.status().value("busy").toBool());
            }
        }}
#endif
    }
    void actualLitecoinRecoveredWallet() {
        const auto config=QString::fromLocal8Bit(qgetenv("MONZERO_LTC_RECOVERED_WALLET_CONFIG"));
        if (config.isEmpty()) QSKIP("Requires an owned isolated recovered-wallet fixture");
        const auto operation=qgetenv("MONZERO_LTC_RECOVERED_WALLET_OPERATION");
        const bool reject=qgetenv("MONZERO_LTC_RECOVERED_WALLET_REJECT")=="1";
        DexEngine engine;QVERIFY(engine.configureLitecoinJournal(config));QVERIFY(engine.requestLitecoinJournalCheck());
        QTRY_VERIFY_WITH_TIMEOUT(!engine.litecoinJournalStatus().value("busy").toBool(),180000);
        QVERIFY(engine.litecoinJournalStatus().value("valid").toBool());
        bool started=false;
        if (operation=="restore") started=engine.restoreLitecoinRecoveredWallet();
        else if (operation=="open") started=engine.openLitecoinRecoveredWallet();
        else if (operation=="check") started=engine.checkLitecoinRecoveredWallet();
        QVERIFY(started);QVERIFY(!engine.checkLitecoinRecoveredWallet());
        QTRY_VERIFY_WITH_TIMEOUT(!engine.litecoinJournalStatus().value("busy").toBool(),300000);
        const auto status=engine.litecoinJournalStatus();
        QCOMPARE(status.value("walletRecoveryState").toString(),reject?QString("unknown"):QString("verified"));
        const auto result=status.value("recoveredWallet").toMap();
        if (reject) {QVERIFY(result.isEmpty());return;}
        QVERIFY(status.value("valid").toBool());QVERIFY(!status.value("walletRestoreAvailable").toBool());
        QCOMPARE(result.value("operation").toString(),QString::fromLatin1(operation));
        QVERIFY(result.value("spendKeyVerified").toBool());QVERIFY(result.value("fundingImported").toBool());
        QVERIFY(status.value("payoutReview").toMap().isEmpty());QVERIFY(status.value("refundReview").toMap().isEmpty());
        QFile output(QString::fromLocal8Bit(qgetenv("MONZERO_LTC_RECOVERED_WALLET_RESULT")));QVERIFY(output.open(QIODevice::WriteOnly));
        QVERIFY(output.setPermissions(QFile::ReadOwner|QFile::WriteOwner));
        output.write(QJsonDocument(QJsonObject::fromVariantMap(result)).toJson(QJsonDocument::Compact));
    }
    void actualLitecoinPaymentPreparation() {
        const auto config=QString::fromLocal8Bit(qgetenv("MONZERO_LTC_PAYMENT_PREPARE_CONFIG"));
        if (config.isEmpty()) QSKIP("Requires an owned isolated recovered-wallet fixture");
        const bool payout=qgetenv("MONZERO_LTC_PAYMENT_PREPARE_ROLE")=="payout";
        DexEngine engine;QVERIFY(engine.configureLitecoinJournal(config));QVERIFY(engine.requestLitecoinJournalCheck());
        QTRY_VERIFY_WITH_TIMEOUT(!engine.litecoinJournalStatus().value("busy").toBool(),180000);
        const QString availability=payout?"payoutPreparationAvailable":"refundPreparationAvailable";
        QVERIFY(engine.litecoinJournalStatus().value(availability).toBool());
        QVERIFY(!(payout?engine.prepareLitecoinRefund():engine.prepareLitecoinPayout()));
        QVERIFY(payout?engine.prepareLitecoinPayout():engine.prepareLitecoinRefund());
        QVERIFY(!(payout?engine.prepareLitecoinPayout():engine.prepareLitecoinRefund()));
        QTRY_VERIFY_WITH_TIMEOUT(!engine.litecoinJournalStatus().value("busy").toBool(),300000);
        const auto status=engine.litecoinJournalStatus();QVERIFY(status.value("valid").toBool());
        QCOMPARE(status.value("paymentPreparationState").toString(),QString("prepared"));
        const auto review=status.value(payout?"payoutReview":"refundReview").toMap();QVERIFY(!review.isEmpty());
        QVERIFY(status.value(payout?"payoutSubmissionAvailable":"refundSubmissionAvailable").toBool());
        QVERIFY(!status.value("snapshot").toMap().value(payout?"nativePayout":"nativeRefundPayout").toMap().value("attempted").toBool());
        QFile output(QString::fromLocal8Bit(qgetenv("MONZERO_LTC_PAYMENT_PREPARE_RESULT")));QVERIFY(output.open(QIODevice::WriteOnly));
        QVERIFY(output.setPermissions(QFile::ReadOwner|QFile::WriteOwner));
        output.write(QJsonDocument(QJsonObject::fromVariantMap(review)).toJson(QJsonDocument::Compact));
    }
    void actualLitecoinFundingSubmission() {
        const auto config=QString::fromLocal8Bit(qgetenv("MONZERO_LTC_FUNDING_SUBMIT_FIXTURE"));
        if (config.isEmpty()) QSKIP("Requires an owned isolated native-funding submission fixture");
        LitecoinJournalJob job;QVERIFY(job.configure(config));QVERIFY(job.refresh());
        QTRY_VERIFY_WITH_TIMEOUT(!job.status().value("busy").toBool(),180000);
        QVERIFY(job.status().value("valid").toBool());
        const bool retry=job.status().value("snapshot").toMap().value("nativeFunding").toMap().value("attempted").toBool();
        QCOMPARE(retry,qgetenv("MONZERO_LTC_FUNDING_RETRY")=="1");
        QVERIFY(job.reviewFunding(retry));
        QTRY_VERIFY_WITH_TIMEOUT(!job.status().value("busy").toBool(),180000);
        QVERIFY(job.status().value("valid").toBool());
        const auto review=job.status().value("fundingReview").toMap();
        const auto token=review.value("commitment").toString();
        QVERIFY(job.status().value("fundingSubmissionAvailable").toBool());
        QVERIFY(!job.submitRefund(token));QVERIFY(!job.submitPayout(token));
        QVERIFY(!job.submitFunding(QString(64,'0')));
        QVERIFY(job.submitFunding(token));QVERIFY(!job.submitFunding(token));
        QVERIFY(job.status().value("fundingReview").toMap().isEmpty());
        QTRY_VERIFY_WITH_TIMEOUT(!job.status().value("busy").toBool(),300000);
        QVERIFY(job.status().value("valid").toBool());
        const auto sent=job.status().value("fundingSubmission").toMap();
        QCOMPARE(sent.value("state").toString(),QString("acknowledged"));
        QCOMPARE(sent.value("txid"),review.value("details").toMap().value("txid"));
        QCOMPARE(sent.value("feeAtoms"),review.value("details").toMap().value("feeAtoms"));
        QVERIFY(!sent.value("chainObserved").toBool());
        QVERIFY(!job.status().value("executable").toBool());
        QVERIFY(job.status().value("refundSubmission").toMap().isEmpty());
        QVERIFY(!job.submitFunding(token));
    }
    void actualLitecoinFundingConfirmation() {
        const auto config=QString::fromLocal8Bit(qgetenv("MONZERO_LTC_FUNDING_CONFIRM_FIXTURE"));
        if (config.isEmpty()) QSKIP("Requires an owned isolated native-funding confirmation fixture");
        const bool reject=qgetenv("MONZERO_LTC_FUNDING_CONFIRM_EXPECT")=="reject";
        LitecoinJournalJob job;QVERIFY(job.configure(config));QVERIFY(job.refresh());
        QTRY_VERIFY_WITH_TIMEOUT(!job.status().value("busy").toBool(),180000);
        QVERIFY(job.status().value("valid").toBool());QVERIFY(job.checkFunding());
        QVERIFY(job.status().value("fundingConfirmation").toMap().isEmpty());
        QTRY_VERIFY_WITH_TIMEOUT(!job.status().value("busy").toBool(),300000);
        QCOMPARE(job.status().value("fundingCheckState").toString(),reject?QString("unverified"):QString("confirmed"));
        QCOMPARE(job.status().value("valid").toBool(),!reject);
        const auto confirmation=job.status().value("fundingConfirmation").toMap();
        if (reject) {QVERIFY(confirmation.isEmpty());}
        else {
            QVERIFY(confirmation.value("confirmations").toString().toULongLong()>=10);
            QVERIFY(!confirmation.value("checkedAt").toString().isEmpty());
            QVERIFY(!confirmation.value("txid").toString().isEmpty());
            QCOMPARE(confirmation.value("fundingAmount").toString(),QString("2"));
        }
        QVERIFY(job.status().value("fundingReview").toMap().isEmpty());
        QVERIFY(!job.status().value("fundingSubmissionAvailable").toBool());
        QVERIFY(!job.status().value("executable").toBool());
    }
    void actualLitecoinPayoutReview() {
        const auto config=QString::fromLocal8Bit(qgetenv("MONZERO_LTC_PAYOUT_REVIEW_FIXTURE"));
        if (config.isEmpty()) QSKIP("Requires an owned isolated completed-payout fixture");
        LitecoinJournalJob job;QVERIFY(job.configure(config));QVERIFY(job.refresh());
        QTRY_VERIFY_WITH_TIMEOUT(!job.status().value("busy").toBool(),180000);
        QVERIFY(job.status().value("valid").toBool());QVERIFY(!job.reviewRefund(true));
        QVERIFY(job.reviewPayout(true));
        QTRY_VERIFY_WITH_TIMEOUT(!job.status().value("busy").toBool(),180000);
        QVERIFY(job.status().value("valid").toBool());
        const auto review=job.status().value("payoutReview").toMap();
        const auto details=review.value("details").toMap();
        const auto snapshot=job.status().value("snapshot").toMap();
        QCOMPARE(details.value("destination"),snapshot.value("xmzPayout"));
        QCOMPARE(details.value("reserveDestination"),snapshot.value("xmzRefund"));
        QCOMPARE(details.value("action").toString(),QString("retransmit"));
        QVERIFY(!review.value("commitment").toString().isEmpty());
        QVERIFY(job.status().value("refundReview").toMap().isEmpty());
        QVERIFY(!job.submitRefund(review.value("commitment").toString()));
        QVERIFY(!job.status().value("executable").toBool());
    }
    void actualLitecoinRefundSubmission() {
        const auto config=QString::fromLocal8Bit(qgetenv("MONZERO_LTC_REFUND_SUBMIT_FIXTURE"));
        if (config.isEmpty()) QSKIP("Requires an owned isolated prepared-refund fixture");
        LitecoinJournalJob job;QVERIFY(job.configure(config));QVERIFY(job.refresh());
        QTRY_VERIFY_WITH_TIMEOUT(!job.status().value("busy").toBool(),180000);
        QVERIFY(job.status().value("valid").toBool());
        QVERIFY(job.reviewRefund(false));
        QTRY_VERIFY_WITH_TIMEOUT(!job.status().value("busy").toBool(),180000);
        QVERIFY(job.status().value("valid").toBool());
        const auto review=job.status().value("refundReview").toMap();
        const auto commitment=review.value("commitment").toString();
        QVERIFY(!commitment.isEmpty());QVERIFY(!job.submitRefund(QString(64,'0')));
        QVERIFY(job.submitRefund(commitment));QVERIFY(!job.submitRefund(commitment));
        QTRY_VERIFY_WITH_TIMEOUT(!job.status().value("busy").toBool(),300000);
        const auto outcome=job.status().value("refundSubmission").toMap();
        QCOMPARE(outcome.value("state").toString(),QString("acknowledged"));
        QCOMPARE(outcome.value("txid"),review.value("details").toMap().value("txid"));
        QVERIFY(!outcome.value("chainObserved").toBool());
        QVERIFY(!job.status().value("executable").toBool());
        QVERIFY(job.status().value("refundReview").toMap().isEmpty());
        QVERIFY(!job.submitRefund(commitment));
    }
    void actualLitecoinRefundConfirmation() {
        const auto config=QString::fromLocal8Bit(qgetenv("MONZERO_LTC_REFUND_SUBMIT_FIXTURE"));
        if (config.isEmpty()) QSKIP("Requires an owned isolated paid-refund fixture");
        const bool rejected=qgetenv("MONZERO_LTC_REFUND_EXPECT_REJECTED")=="1";
        LitecoinJournalJob job;QVERIFY(job.configure(config));QVERIFY(job.refresh());
        QTRY_VERIFY_WITH_TIMEOUT(!job.status().value("busy").toBool(),180000);
        QVERIFY(job.status().value("valid").toBool());QVERIFY(job.checkRefund());
        QTRY_VERIFY_WITH_TIMEOUT(!job.status().value("busy").toBool(),300000);
        QCOMPARE(job.status().value("refundCheckState").toString(),rejected?QString("unverified"):QString("confirmed"));
        const auto result=job.status().value("refundConfirmation").toMap();
        if (rejected) QVERIFY(result.isEmpty());
        else {
            QVERIFY(result.value("chainObserved").toBool());
            QVERIFY(result.value("confirmations").toString().toULongLong()>=10);
            QVERIFY(!result.value("txid").toString().isEmpty());
        }
        QVERIFY(!job.status().value("executable").toBool());
        QVERIFY(job.status().value("refundReview").toMap().isEmpty());
    }
    void actualLitecoinPayoutSubmission() {
        const auto config=QString::fromLocal8Bit(qgetenv("MONZERO_LTC_PAYOUT_SUBMIT_FIXTURE"));
        if (config.isEmpty()) QSKIP("Requires an owned isolated prepared-payout fixture");
        LitecoinJournalJob job;QVERIFY(job.configure(config));QVERIFY(job.refresh());
        QTRY_VERIFY_WITH_TIMEOUT(!job.status().value("busy").toBool(),180000);
        QVERIFY(job.status().value("valid").toBool());
        QVERIFY(job.reviewPayout(false));
        QTRY_VERIFY_WITH_TIMEOUT(!job.status().value("busy").toBool(),180000);
        QVERIFY(job.status().value("valid").toBool());
        const auto review=job.status().value("payoutReview").toMap();
        const auto commitment=review.value("commitment").toString();
        QVERIFY(!commitment.isEmpty());QVERIFY(!job.submitPayout(QString(64,'0')));
        QVERIFY(job.submitPayout(commitment));QVERIFY(!job.submitPayout(commitment));
        QTRY_VERIFY_WITH_TIMEOUT(!job.status().value("busy").toBool(),300000);
        const auto outcome=job.status().value("payoutSubmission").toMap();
        QCOMPARE(outcome.value("state").toString(),QString("acknowledged"));
        QCOMPARE(outcome.value("txid"),review.value("details").toMap().value("txid"));
        QVERIFY(!outcome.value("chainObserved").toBool());
        QVERIFY(!job.status().value("executable").toBool());
        QVERIFY(job.status().value("payoutReview").toMap().isEmpty());
        QVERIFY(!job.submitPayout(commitment));
    }
    void actualLitecoinPayoutConfirmation() {
        const auto config=QString::fromLocal8Bit(qgetenv("MONZERO_LTC_PAYOUT_SUBMIT_FIXTURE"));
        if (config.isEmpty()) QSKIP("Requires an owned isolated paid-payout fixture");
        const bool rejected=qgetenv("MONZERO_LTC_PAYOUT_EXPECT_REJECTED")=="1";
        LitecoinJournalJob job;QVERIFY(job.configure(config));QVERIFY(job.refresh());
        QTRY_VERIFY_WITH_TIMEOUT(!job.status().value("busy").toBool(),180000);
        QVERIFY(job.status().value("valid").toBool());QVERIFY(job.checkPayout());
        QTRY_VERIFY_WITH_TIMEOUT(!job.status().value("busy").toBool(),300000);
        QCOMPARE(job.status().value("payoutCheckState").toString(),rejected?QString("unverified"):QString("confirmed"));
        const auto result=job.status().value("payoutConfirmation").toMap();
        if (rejected) QVERIFY(result.isEmpty());
        else {
            QVERIFY(result.value("chainObserved").toBool());
            QVERIFY(result.value("confirmations").toString().toULongLong()>=10);
            QVERIFY(!result.value("txid").toString().isEmpty());
        }
        QVERIFY(!job.status().value("executable").toBool());
        QVERIFY(job.status().value("payoutReview").toMap().isEmpty());
    }
    void litecoinJournalTransportRejectsAuthorityAndContextChanges() {
#ifdef Q_OS_LINUX
        const QString trade="12345678-1234-4234-8234-123456789abc";
        const QJsonObject payment{{"prepared",true},{"attempted",true},{"acknowledged",true}};
        const QJsonObject recovery{{"attempted",false},{"acknowledged",false}};
        QJsonObject snapshot{{"schema","monzero-ltc-journal-status-v1"},{"tradeId",trade},
            {"quoteCommitment",QString(64,'a')},{"role","native-funder"},{"ltcNetwork","ltc-regtest"},
            {"xmzGenesis",QString(64,'b')},{"ltcAtoms","18446744073709551615"},{"xmzAtoms","18446744073709551615"},
            {"ltcPayout","fixture-ltc-payout"},{"ltcRefund","fixture-ltc-refund"},
            {"xmzPayout","fixture-xmz-payout"},{"xmzRefund","fixture-xmz-refund"},
            {"keysReady",true},{"recoveryIntentRetained",true},{"nativeClaimRetained",false},{"nativeRefundRetained",true},
            {"journalValidated",true},{"chainObserved",false},{"executable",false},
            {"nativeFunding",payment},{"litecoinRedemption",payment},{"nativePayout",payment},{"nativeRefundPayout",payment},
            {"litecoinRecovery",QJsonObject{{"cancel",recovery},{"punish",recovery}}}};
        // Synthetic helper output tests the GUI boundary, not chain or signature evidence.
        for (int testCase=0;testCase<7;++testCase) {
            QTemporaryDir dir;QVERIFY(dir.isValid());
            auto result=snapshot;
            if (testCase==1) result["executable"]=true;
            if (testCase==2) result["chainObserved"]=true;
            if (testCase==3) result["tradeId"]="87654321-1234-4234-8234-123456789abc";
            if (testCase==5) result["privateKey"]="unexpected";
            if (testCase==6) result["nativeRefundPayout"]=QJsonObject{{"prepared",false},{"attempted",true},{"acknowledged",true}};
            const auto encoded=QJsonDocument(result).toJson(QJsonDocument::Compact).toBase64();
            const auto program=dir.path()+"/helper";
            QFile helper(program);QVERIFY(helper.open(QIODevice::WriteOnly));
            QByteArray script="#!/usr/bin/python3\nimport json,sys,base64\nr=json.load(sys.stdin)\ns=json.loads(base64.b64decode('"+encoded+"'))\n";
            script+="sys.stdout.write(json.dumps({'schema':'monzero-ltc-journal-response-v1','requestId':";
            script+=testCase==4?"'wrong-request'":"r['requestId']";
            script+=",'snapshot':s},sort_keys=True,separators=(',',':')))\n";
            QCOMPARE(helper.write(script),qint64(script.size()));helper.close();
            QVERIFY(helper.setPermissions(QFile::ReadOwner|QFile::WriteOwner|QFile::ExeOwner));
            const auto digest=QString::fromLatin1(QCryptographicHash::hash(script,QCryptographicHash::Sha256).toHex());
            const auto path=dir.path()+"/config.json";
            QFile config(path);QVERIFY(config.open(QIODevice::WriteOnly));
            const auto bytes=QJsonDocument(QJsonObject{{"schema","monzero-private-ltc-journal-v1"},
                {"helper",program},{"helperDigest",digest},{"tradeId",trade},{"role","native-funder"},
                {"metadataDirectory",dir.path()},{"snapshotDirectory",dir.path()},
                {"pins",QJsonArray{}},{"policy",QJsonObject{}}}).toJson(QJsonDocument::Compact);
            QCOMPARE(config.write(bytes),qint64(bytes.size()));config.close();
            QVERIFY(config.setPermissions(QFile::ReadOwner|QFile::WriteOwner));
            LitecoinJournalJob job;
            QVERIFY(!job.refresh());QVERIFY(job.configure(path));QVERIFY(!job.configure(path));
            QVERIFY(job.refresh());QVERIFY(!job.refresh());
            QTRY_VERIFY_WITH_TIMEOUT(!job.status().value("busy").toBool(),10000);
            QCOMPARE(job.status().value("valid").toBool(),testCase==0);
            const auto amounts=job.status().value("amounts").toMap();
            if (testCase==0) {
                QCOMPARE(amounts.value("ltc").toString(),QString("184467440737.09551615"));
                QCOMPARE(amounts.value("xmzLock").toString(),QString("184467440.73709551615"));
            } else QVERIFY(amounts.isEmpty());
            QVERIFY(!job.status().value("executable").toBool());
            QVERIFY(config.setPermissions(QFile::ReadOwner|QFile::WriteOwner|QFile::ReadOther));
            QVERIFY(!job.refresh());QVERIFY(!job.status().value("valid").toBool());
            QVERIFY(job.status().value("amounts").toMap().isEmpty());
        }
#endif
    }
    void litecoinRefundReviewBindsRetainedPaymentAndClearsStaleData() {
#ifdef Q_OS_LINUX
        const QString trade="12345678-1234-4234-8234-123456789abc";
        const QJsonObject payment{{"prepared",true},{"attempted",true},{"acknowledged",true}};
        const QJsonObject recovery{{"attempted",false},{"acknowledged",false}};
        QJsonObject snapshot{{"schema","monzero-ltc-journal-status-v1"},{"tradeId",trade},
            {"quoteCommitment",QString(64,'a')},{"role","native-funder"},{"ltcNetwork","ltc-regtest"},
            {"xmzGenesis",QString(64,'b')},{"ltcAtoms","18446744073709551615"},{"xmzAtoms","18446744073709551615"},
            {"ltcPayout","fixture-ltc-payout"},{"ltcRefund","fixture-ltc-refund"},
            {"xmzPayout","fixture-xmz-payout"},{"xmzRefund","fixture-xmz-refund"},
            {"keysReady",true},{"recoveryIntentRetained",true},{"nativeClaimRetained",false},{"nativeRefundRetained",true},
            {"journalValidated",true},{"chainObserved",false},{"executable",false},
            {"nativeFunding",payment},{"litecoinRedemption",payment},{"nativePayout",payment},{"nativeRefundPayout",payment},
            {"litecoinRecovery",QJsonObject{{"cancel",recovery},{"punish",recovery}}}};
        // Synthetic helper output tests the GUI boundary, not chain or signature evidence.
        for (int testCase=0;testCase<9;++testCase) {
            QTemporaryDir dir;QVERIFY(dir.isValid());
            auto result=snapshot;
            const bool retransmit=testCase!=8;
            if (!retransmit) result["nativeRefundPayout"]=QJsonObject{{"prepared",true},{"attempted",false},{"acknowledged",false}};
            const auto encoded=QJsonDocument(result).toJson(QJsonDocument::Compact).toBase64();
            const auto program=dir.path()+"/helper";
            QFile helper(program);QVERIFY(helper.open(QIODevice::WriteOnly));
            QByteArray script="#!/usr/bin/python3\nimport json,sys,base64\nr=json.load(sys.stdin)\ns=json.loads(base64.b64decode('"+encoded+"'))\n";
            script+="import hashlib\nresponse={'schema':'monzero-ltc-journal-response-v1','requestId':r['requestId'],'snapshot':s}\n";
            script+="if r['schema']=='monzero-ltc-refund-review-request-v1':\n";
            script+=" d={'schema':'monzero-ltc-native-refund-review-v1','tradeId':s['tradeId'],'quoteCommitment':s['quoteCommitment'],'journalCommitment':'c'*64,'preparedCommitment':'d'*64,'dispatchCommitment':('e'*64 if r['action']=='retransmit' else None),'action':r['action'],'txid':'f'*64,'destination':s['xmzRefund'],'refundAtoms':str(int(s['xmzAtoms'])-2),'feeAtoms':'2','maximumFeeAtoms':'3','lockedAtoms':s['xmzAtoms'],'chainObserved':False}\n";
            if (testCase==1) script+=" d['destination']='wrong-recipient'\n";
            if (testCase==2) script+=" d['feeAtoms']='4'\n";
            if (testCase==3) script+=" d['refundAtoms']='1'\n";
            if (testCase==4) script+=" d['action']='send'\n";
            if (testCase==5) script+=" d['chainObserved']=True\n";
            if (testCase==6) script+=" d['privateKey']='unexpected'\n";
            script+=" c=hashlib.sha256(b'MONZERO-LTC-NATIVE-REFUND-APPROVAL-V1\\0'+json.dumps(d,sort_keys=True,separators=(',',':')).encode()).hexdigest()\n";
            if (testCase==7) script+=" c='0'*64\n";
            script+=" response.update(schema='monzero-ltc-refund-review-response-v1',review={'details':d,'commitment':c})\n";
            script+="sys.stdout.write(json.dumps(response,sort_keys=True,separators=(',',':')))\n";
            QCOMPARE(helper.write(script),qint64(script.size()));helper.close();
            QVERIFY(helper.setPermissions(QFile::ReadOwner|QFile::WriteOwner|QFile::ExeOwner));
            const auto digest=QString::fromLatin1(QCryptographicHash::hash(script,QCryptographicHash::Sha256).toHex());
            const auto path=dir.path()+"/config.json";
            QFile config(path);QVERIFY(config.open(QIODevice::WriteOnly));
            const auto bytes=QJsonDocument(QJsonObject{{"schema","monzero-private-ltc-journal-v1"},
                {"helper",program},{"helperDigest",digest},{"tradeId",trade},{"role","native-funder"},
                {"metadataDirectory",dir.path()},{"snapshotDirectory",dir.path()},
                {"pins",QJsonArray{}},{"policy",QJsonObject{}}}).toJson(QJsonDocument::Compact);
            QCOMPARE(config.write(bytes),qint64(bytes.size()));config.close();
            QVERIFY(config.setPermissions(QFile::ReadOwner|QFile::WriteOwner));
            LitecoinJournalJob job;
            QVERIFY(!job.refresh());QVERIFY(job.configure(path));QVERIFY(!job.configure(path));
            QVERIFY(job.refresh());QVERIFY(!job.refresh());
            QTRY_VERIFY_WITH_TIMEOUT(!job.status().value("busy").toBool(),10000);
            QVERIFY(job.status().value("valid").toBool());
            QVERIFY(!job.reviewRefund(!retransmit)); // The review action must match the retained attempt.
            QVERIFY(job.reviewRefund(retransmit));QVERIFY(!job.reviewRefund(retransmit));
            QVERIFY(job.status().value("refundReview").toMap().isEmpty());
            QTRY_VERIFY_WITH_TIMEOUT(!job.status().value("busy").toBool(),10000);
            QCOMPARE(job.status().value("valid").toBool(),(testCase==0 || testCase==8));
            const auto review=job.status().value("refundReview").toMap();
            if ((testCase==0 || testCase==8)) {
                QCOMPARE(review.value("amounts").toMap().value("refundAtoms").toString(),QString("184467440.73709551613"));
                QCOMPARE(review.value("amounts").toMap().value("feeAtoms").toString(),QString("0.00000000002"));
            } else QVERIFY(review.isEmpty());
            QVERIFY(!job.status().value("executable").toBool());
            QVERIFY(config.setPermissions(QFile::ReadOwner|QFile::WriteOwner|QFile::ReadOther));
            QVERIFY(!job.refresh());QVERIFY(!job.status().value("valid").toBool());
            QVERIFY(job.status().value("amounts").toMap().isEmpty());
            QVERIFY(job.status().value("refundReview").toMap().isEmpty());
        }
#endif
    }
    void litecoinFundingReviewBindsRetainedSourceAndSafety() {
#ifdef Q_OS_LINUX
        const QString trade="12345678-1234-4234-8234-123456789abc";
        const QJsonObject payment{{"prepared",true},{"attempted",true},{"acknowledged",true}};
        const QJsonObject recovery{{"attempted",false},{"acknowledged",false}};
        QJsonObject snapshot{{"schema","monzero-ltc-journal-status-v1"},{"tradeId",trade},
            {"quoteCommitment",QString(64,'a')},{"role","native-funder"},{"ltcNetwork","ltc-regtest"},
            {"xmzGenesis",QString(64,'b')},{"ltcAtoms","18446744073709551615"},{"xmzAtoms","18446744073709551613"},
            {"ltcPayout","fixture-ltc-payout"},{"ltcRefund","fixture-ltc-refund"},
            {"xmzPayout","fixture-xmz-payout"},{"xmzRefund","fixture-xmz-refund"},
            {"keysReady",true},{"recoveryIntentRetained",true},{"nativeClaimRetained",false},{"nativeRefundRetained",true},
            {"journalValidated",true},{"chainObserved",false},{"executable",false},
            {"nativeFunding",payment},{"litecoinRedemption",payment},{"nativePayout",payment},{"nativeRefundPayout",payment},
            {"litecoinRecovery",QJsonObject{{"cancel",recovery},{"punish",recovery}}}};
        // Synthetic helper output tests the GUI boundary, not chain or signature evidence.
        for (int testCase=0;testCase<26;++testCase) {
            QTemporaryDir dir;QVERIFY(dir.isValid());
            const bool preparing=testCase>=19;
            auto result=snapshot;
            const bool retransmit=testCase!=8 && !preparing;
            if (!retransmit) result["nativeFunding"]=QJsonObject{{"prepared",true},{"attempted",false},{"acknowledged",false}};
            if (preparing) result["nativeFunding"]=QJsonObject{{"prepared",false},{"attempted",false},{"acknowledged",false}};
            const auto encoded=QJsonDocument(result).toJson(QJsonDocument::Compact).toBase64();
            const auto program=dir.path()+"/helper";
            QFile helper(program);QVERIFY(helper.open(QIODevice::WriteOnly));
            QByteArray script="#!/usr/bin/python3\nimport json,sys,base64\nr=json.load(sys.stdin)\ns=json.loads(base64.b64decode('"+encoded+"'))\n";
            script+="import hashlib\nresponse={'schema':'monzero-ltc-journal-response-v1','requestId':r['requestId'],'snapshot':s}\n";
            if (preparing) script+="if r['schema']=='monzero-ltc-funding-prepare-request-v1':\n r['schema']='monzero-ltc-funding-review-request-v1';r['action']='send';s['nativeFunding']['prepared']=True\n";
            script+="if r['schema']=='monzero-ltc-funding-review-request-v1':\n";
            script+=" d={'schema':'monzero-ltc-native-funding-review-v1','tradeId':s['tradeId'],'quoteCommitment':s['quoteCommitment'],'journalCommitment':'c'*64,'preparedCommitment':'d'*64,'dispatchCommitment':('e'*64 if r['action']=='retransmit' else None),'action':r['action'],'txid':'f'*64,'wallet':'F'*95,'account':0,'priority':1,'destination':'G'*95,'amountAtoms':s['xmzAtoms'],'feeAtoms':'2','maximumFeeAtoms':'3','totalDebitAtoms':str(int(s['xmzAtoms'])+2),'ltcContract':'rltc1'+'q'*58,'ltcAtoms':s['ltcAtoms'],'safetyBlocks':str(r['safetyBlocks']),'expiresAt':'2000000000','chainObserved':False}\n";
            if (testCase==20) script+=" d['wallet']='H'*95\n";
            if (testCase==21) script+=" d['account']=1\n";
            if (testCase==22) script+=" d['priority']=2\n";
            if (testCase==23) script+=" s['xmzRefund']='changed-refund'\n";
            if (testCase==24) script+=" response['requestId']='wrong-request'\n";
            if (testCase==25) script+=" sys.exit(1)\n";
            if (testCase==1) script+=" d['destination']='wrong-recipient'\n";
            if (testCase==2) script+=" d['feeAtoms']='4'\n";
            if (testCase==3) script+=" d['amountAtoms']='1'\n";
            if (testCase==4) script+=" d['action']='send'\n";
            if (testCase==5) script+=" d['chainObserved']=True\n";
            if (testCase==6) script+=" d['privateKey']='unexpected'\n";
            if (testCase==9) script+=" d['safetyBlocks']='3'\n";
            if (testCase==10) script+=" d['totalDebitAtoms']='1'\n";
            if (testCase==11) script+=" d['wallet']='0'*95\n";
            if (testCase==12) script+=" d['priority']=1.5\n";
            if (testCase==13) script+=" d['account']=-1\n";
            if (testCase==14) script+=" d['expiresAt']='0'\n";
            if (testCase==15) script+=" d['ltcContract']='ltc1'+'q'*58\n";
            if (testCase==16) script+=" d['feeAtoms']='3';d['totalDebitAtoms']='0'\n";
            if (testCase==18) script+=" d['ltcAtoms']='1'\n";
            script+=" c=hashlib.sha256(b'MONZERO-LTC-NATIVE-FUNDING-APPROVAL-V1\\0'+json.dumps(d,sort_keys=True,separators=(',',':')).encode()).hexdigest()\n";
            if (testCase==17) script+=" c=hashlib.sha256(b'MONZERO-LTC-NATIVE-REFUND-APPROVAL-V1\\0'+json.dumps(d,sort_keys=True,separators=(',',':')).encode()).hexdigest()\n";
            if (testCase==7) script+=" c='0'*64\n";
            script+=" response.update(schema='monzero-ltc-funding-review-response-v1',review={'details':d,'commitment':c})\n";
            if (preparing) script+=" response['schema']='monzero-ltc-funding-prepare-response-v1'\n";
            script+="sys.stdout.write(json.dumps(response,sort_keys=True,separators=(',',':')))\n";
            QCOMPARE(helper.write(script),qint64(script.size()));helper.close();
            QVERIFY(helper.setPermissions(QFile::ReadOwner|QFile::WriteOwner|QFile::ExeOwner));
            const auto digest=QString::fromLatin1(QCryptographicHash::hash(script,QCryptographicHash::Sha256).toHex());
            const auto rpcPath=dir.path()+"/refund-rpc.json";
            QFile rpcFile(rpcPath);QVERIFY(rpcFile.open(QIODevice::WriteOnly));rpcFile.write(preparing?QJsonDocument(QJsonObject{{"schema","monzero-private-ltc-funding-rpc-v2"},
                {"source",QJsonObject{{"wallet",QString(95,'F')},{"account",0},{"priority",1}}}}).toJson(QJsonDocument::Compact):QByteArray("{}"));rpcFile.close();
            QVERIFY(rpcFile.setPermissions(QFile::ReadOwner|QFile::WriteOwner));
            const auto path=dir.path()+"/config.json";
            QFile config(path);QVERIFY(config.open(QIODevice::WriteOnly));
            const auto bytes=QJsonDocument(QJsonObject{{"schema",preparing?"monzero-private-ltc-journal-v4":"monzero-private-ltc-journal-v2"},{preparing?"fundingRpcFile":"refundRpcFile",rpcPath},
                {"helper",program},{"helperDigest",digest},{"tradeId",trade},{"role","native-funder"},
                {"metadataDirectory",dir.path()},{"snapshotDirectory",dir.path()},
                {"pins",QJsonArray{}},{"policy",QJsonObject{{"ltc_network","ltc-regtest"},{"xmz_confirmations",10},{"ltc_confirmations",2},{"xmz_genesis",QString(64,'b')}}}}).toJson(QJsonDocument::Compact);
            QCOMPARE(config.write(bytes),qint64(bytes.size()));config.close();
            QVERIFY(config.setPermissions(QFile::ReadOwner|QFile::WriteOwner));
            LitecoinJournalJob job;
            QVERIFY(!job.refresh());QVERIFY(job.configure(path));QVERIFY(!job.configure(path));
            QVERIFY(job.refresh());QVERIFY(!job.refresh());
            QTRY_VERIFY_WITH_TIMEOUT(!job.status().value("busy").toBool(),10000);
            QVERIFY(job.status().value("valid").toBool());
            if (preparing) {
                QVERIFY(job.prepareFunding());QVERIFY(!job.prepareFunding());
                QTRY_VERIFY_WITH_TIMEOUT(!job.status().value("busy").toBool(),10000);
                QCOMPARE(job.status().value("valid").toBool(),testCase==19);
                QCOMPARE(job.status().value("fundingPreparationState").toString(),QString(testCase==19?"prepared":"unknown"));
                QCOMPARE(job.status().value("fundingReview").toMap().isEmpty(),testCase!=19);
                QVERIFY(!job.prepareFunding());
                continue;
            }
            QVERIFY(!job.reviewPayout(retransmit));QVERIFY(!job.reviewFunding(retransmit,0));
            QVERIFY(!job.reviewFunding(!retransmit)); // The review action must match the retained attempt.
            QVERIFY(job.reviewFunding(retransmit));QVERIFY(!job.reviewFunding(retransmit));
            QVERIFY(job.status().value("fundingReview").toMap().isEmpty());
            QTRY_VERIFY_WITH_TIMEOUT(!job.status().value("busy").toBool(),10000);
            QCOMPARE(job.status().value("valid").toBool(),(testCase==0 || testCase==8));
            const auto review=job.status().value("fundingReview").toMap();
            if ((testCase==0 || testCase==8)) {
                QCOMPARE(review.value("amounts").toMap().value("amountAtoms").toString(),QString("184467440.73709551613"));
                QCOMPARE(review.value("amounts").toMap().value("totalDebitAtoms").toString(),QString("184467440.73709551615"));
                QVERIFY(!review.value("expiresAtUtc").toString().isEmpty());
                QCOMPARE(review.value("amounts").toMap().value("feeAtoms").toString(),QString("0.00000000002"));
            } else QVERIFY(review.isEmpty());
            QVERIFY(!job.submitRefund(review.value("commitment").toString()));
            QVERIFY(!job.submitPayout(review.value("commitment").toString()));
            QVERIFY(job.status().value("refundReview").toMap().isEmpty());
            QVERIFY(!job.status().value("refundSubmissionAvailable").toBool());
            QVERIFY(!job.status().value("executable").toBool());
            QVERIFY(config.setPermissions(QFile::ReadOwner|QFile::WriteOwner|QFile::ReadOther));
            QVERIFY(!job.refresh());QVERIFY(!job.status().value("valid").toBool());
            QVERIFY(job.status().value("amounts").toMap().isEmpty());
            QVERIFY(job.status().value("fundingReview").toMap().isEmpty());
        }
#endif
    }
    void litecoinPayoutReviewBindsRetainedPaymentAndClearsStaleData() {
#ifdef Q_OS_LINUX
        const QString trade="12345678-1234-4234-8234-123456789abc";
        const QJsonObject payment{{"prepared",true},{"attempted",true},{"acknowledged",true}};
        const QJsonObject recovery{{"attempted",false},{"acknowledged",false}};
        QJsonObject snapshot{{"schema","monzero-ltc-journal-status-v1"},{"tradeId",trade},
            {"quoteCommitment",QString(64,'a')},{"role","litecoin-funder"},{"ltcNetwork","ltc-regtest"},
            {"xmzGenesis",QString(64,'b')},{"ltcAtoms","18446744073709551615"},{"xmzAtoms","18446744073709551615"},
            {"ltcPayout","fixture-ltc-payout"},{"ltcRefund","fixture-ltc-refund"},
            {"xmzPayout","fixture-xmz-payout"},{"xmzRefund","fixture-xmz-refund"},
            {"keysReady",true},{"recoveryIntentRetained",true},{"nativeClaimRetained",false},{"nativeRefundRetained",true},
            {"journalValidated",true},{"chainObserved",false},{"executable",false},
            {"nativeFunding",payment},{"litecoinRedemption",payment},{"nativePayout",payment},{"nativeRefundPayout",payment},
            {"litecoinRecovery",QJsonObject{{"cancel",recovery},{"refund",recovery}}}};
        // Synthetic helper output tests the GUI boundary, not chain or signature evidence.
        for (int testCase=0;testCase<15;++testCase) {
            QTemporaryDir dir;QVERIFY(dir.isValid());
            auto result=snapshot;
            const bool retransmit=testCase!=8;
            if (!retransmit) result["nativePayout"]=QJsonObject{{"prepared",true},{"attempted",false},{"acknowledged",false}};
            const auto encoded=QJsonDocument(result).toJson(QJsonDocument::Compact).toBase64();
            const auto program=dir.path()+"/helper";
            QFile helper(program);QVERIFY(helper.open(QIODevice::WriteOnly));
            QByteArray script="#!/usr/bin/python3\nimport json,sys,base64\nr=json.load(sys.stdin)\ns=json.loads(base64.b64decode('"+encoded+"'))\n";
            script+="import hashlib\nresponse={'schema':'monzero-ltc-journal-response-v1','requestId':r['requestId'],'snapshot':s}\n";
            script+="if r['schema']=='monzero-ltc-payout-review-request-v1':\n";
            script+=" d={'schema':'monzero-ltc-native-payout-review-v1','tradeId':s['tradeId'],'quoteCommitment':s['quoteCommitment'],'journalCommitment':'c'*64,'preparedCommitment':'d'*64,'dispatchCommitment':('e'*64 if r['action']=='retransmit' else None),'action':r['action'],'txid':'f'*64,'destination':s['xmzPayout'],'reserveDestination':s['xmzRefund'],'reserveReturnAtoms':'7','payoutAtoms':str(int(s['xmzAtoms'])-9),'feeAtoms':'2','maximumFeeAtoms':'3','lockedAtoms':s['xmzAtoms'],'chainObserved':False}\n";
            if (testCase==1) script+=" d['destination']='wrong-recipient'\n";
            if (testCase==2) script+=" d['feeAtoms']='4'\n";
            if (testCase==3) script+=" d['payoutAtoms']='1'\n";
            if (testCase==4) script+=" d['action']='send'\n";
            if (testCase==5) script+=" d['chainObserved']=True\n";
            if (testCase==6) script+=" d['privateKey']='unexpected'\n";
            if (testCase==9) script+=" d['reserveReturnAtoms']='8'\n";
            if (testCase==10) script+=" d['reserveDestination']='wrong-reserve-recipient'\n";
            if (testCase==11) script+=" d['reserveReturnAtoms']='18446744073709551615'\n";
            if (testCase==12) script+=" d['payoutAtoms']='01'\n";
            if (testCase==14) script+=" d['reserveReturnAtoms']='0';d['payoutAtoms']=str(int(s['xmzAtoms'])-2)\n";
            script+=" c=hashlib.sha256(b'MONZERO-LTC-NATIVE-PAYOUT-APPROVAL-V1\\0'+json.dumps(d,sort_keys=True,separators=(',',':')).encode()).hexdigest()\n";
            if (testCase==13) script+=" c=hashlib.sha256(b'MONZERO-LTC-NATIVE-REFUND-APPROVAL-V1\\0'+json.dumps(d,sort_keys=True,separators=(',',':')).encode()).hexdigest()\n";
            if (testCase==7) script+=" c='0'*64\n";
            script+=" response.update(schema='monzero-ltc-payout-review-response-v1',review={'details':d,'commitment':c})\n";
            script+="sys.stdout.write(json.dumps(response,sort_keys=True,separators=(',',':')))\n";
            QCOMPARE(helper.write(script),qint64(script.size()));helper.close();
            QVERIFY(helper.setPermissions(QFile::ReadOwner|QFile::WriteOwner|QFile::ExeOwner));
            const auto digest=QString::fromLatin1(QCryptographicHash::hash(script,QCryptographicHash::Sha256).toHex());
            const auto path=dir.path()+"/config.json";
            QFile config(path);QVERIFY(config.open(QIODevice::WriteOnly));
            const auto bytes=QJsonDocument(QJsonObject{{"schema","monzero-private-ltc-journal-v1"},
                {"helper",program},{"helperDigest",digest},{"tradeId",trade},{"role","litecoin-funder"},
                {"metadataDirectory",dir.path()},{"snapshotDirectory",dir.path()},
                {"pins",QJsonArray{}},{"policy",QJsonObject{}}}).toJson(QJsonDocument::Compact);
            QCOMPARE(config.write(bytes),qint64(bytes.size()));config.close();
            QVERIFY(config.setPermissions(QFile::ReadOwner|QFile::WriteOwner));
            LitecoinJournalJob job;
            QVERIFY(!job.refresh());QVERIFY(job.configure(path));QVERIFY(!job.configure(path));
            QVERIFY(job.refresh());QVERIFY(!job.refresh());
            QTRY_VERIFY_WITH_TIMEOUT(!job.status().value("busy").toBool(),10000);
            QVERIFY(job.status().value("valid").toBool());
            QVERIFY(!job.reviewRefund(retransmit));
            QVERIFY(!job.reviewPayout(!retransmit)); // The review action must match the retained attempt.
            QVERIFY(job.reviewPayout(retransmit));QVERIFY(!job.reviewPayout(retransmit));
            QVERIFY(job.status().value("payoutReview").toMap().isEmpty());
            QTRY_VERIFY_WITH_TIMEOUT(!job.status().value("busy").toBool(),10000);
            QCOMPARE(job.status().value("valid").toBool(),(testCase==0 || testCase==8 || testCase==14));
            const auto review=job.status().value("payoutReview").toMap();
            if ((testCase==0 || testCase==8 || testCase==14)) {
                QCOMPARE(review.value("amounts").toMap().value("payoutAtoms").toString(),testCase==14?QString("184467440.73709551613"):QString("184467440.73709551606"));
                QCOMPARE(review.value("amounts").toMap().value("feeAtoms").toString(),QString("0.00000000002"));
            } else QVERIFY(review.isEmpty());
            QVERIFY(job.status().value("refundReview").toMap().isEmpty());
            QVERIFY(!job.submitRefund(review.value("commitment").toString()));
            QVERIFY(!job.status().value("executable").toBool());
            QVERIFY(config.setPermissions(QFile::ReadOwner|QFile::WriteOwner|QFile::ReadOther));
            QVERIFY(!job.refresh());QVERIFY(!job.status().value("valid").toBool());
            QVERIFY(job.status().value("amounts").toMap().isEmpty());
            QVERIFY(job.status().value("payoutReview").toMap().isEmpty());
        }
#endif
    }
    void litecoinRefundSubmissionRequiresCurrentReviewAndKeepsUnknownOutcomes() {
#ifdef Q_OS_LINUX
        const QString trade="12345678-1234-4234-8234-123456789abc";
        const QJsonObject payment{{"prepared",true},{"attempted",true},{"acknowledged",true}};
        const QJsonObject recovery{{"attempted",false},{"acknowledged",false}};
        QJsonObject snapshot{{"schema","monzero-ltc-journal-status-v1"},{"tradeId",trade},
            {"quoteCommitment",QString(64,'a')},{"role","native-funder"},{"ltcNetwork","ltc-regtest"},
            {"xmzGenesis",QString(64,'b')},{"ltcAtoms","18446744073709551615"},{"xmzAtoms","18446744073709551615"},
            {"ltcPayout","fixture-ltc-payout"},{"ltcRefund","fixture-ltc-refund"},
            {"xmzPayout","fixture-xmz-payout"},{"xmzRefund","fixture-xmz-refund"},
            {"keysReady",true},{"recoveryIntentRetained",true},{"nativeClaimRetained",false},{"nativeRefundRetained",true},
            {"journalValidated",true},{"chainObserved",false},{"executable",false},
            {"nativeFunding",payment},{"litecoinRedemption",payment},{"nativePayout",payment},{"nativeRefundPayout",payment},
            {"litecoinRecovery",QJsonObject{{"cancel",recovery},{"punish",recovery}}}};
        // Synthetic helper output tests the GUI boundary, not chain or signature evidence.
        for (int testCase=0;testCase<6;++testCase) {
            QTemporaryDir dir;QVERIFY(dir.isValid());
            auto result=snapshot;
            const bool retransmit=false;
            if (!retransmit) result["nativeRefundPayout"]=QJsonObject{{"prepared",true},{"attempted",false},{"acknowledged",false}};
            const auto encoded=QJsonDocument(result).toJson(QJsonDocument::Compact).toBase64();
            const auto program=dir.path()+"/helper";
            QFile helper(program);QVERIFY(helper.open(QIODevice::WriteOnly));
            QByteArray script="#!/usr/bin/python3\nimport json,sys,base64\nr=json.load(sys.stdin)\ns=json.loads(base64.b64decode('"+encoded+"'))\n";
            script+="import hashlib\nresponse={'schema':'monzero-ltc-journal-response-v1','requestId':r['requestId'],'snapshot':s}\n";
            script+="if r['schema']=='monzero-ltc-refund-review-request-v1':\n";
            script+=" d={'schema':'monzero-ltc-native-refund-review-v1','tradeId':s['tradeId'],'quoteCommitment':s['quoteCommitment'],'journalCommitment':'c'*64,'preparedCommitment':'d'*64,'dispatchCommitment':('e'*64 if r['action']=='retransmit' else None),'action':r['action'],'txid':'f'*64,'destination':s['xmzRefund'],'refundAtoms':str(int(s['xmzAtoms'])-2),'feeAtoms':'2','maximumFeeAtoms':'3','lockedAtoms':s['xmzAtoms'],'chainObserved':False}\n";
            script+=" c=hashlib.sha256(b'MONZERO-LTC-NATIVE-REFUND-APPROVAL-V1\\0'+json.dumps(d,sort_keys=True,separators=(',',':')).encode()).hexdigest()\n";
            script+=" response.update(schema='monzero-ltc-refund-review-response-v1',review={'details':d,'commitment':c})\n";
            script+="if r['schema']=='monzero-ltc-refund-submit-request-v1':\n";
            script+=" import pathlib\n pathlib.Path(__file__+'.submitted').write_text('attempted')\n";
            if (testCase==1) script+=" sys.exit(2)\n";
            script+=" s['nativeRefundPayout']={'prepared':True,'attempted':True,'acknowledged':True}\n response.update(schema='monzero-ltc-refund-submit-response-v1',outcome={'state':'acknowledged','txid':'f'*64,'feeAtoms':'2','chainObserved':False,'executable':False})\n";
            if (testCase==2) script+=" response['outcome']['txid']='0'*64\n";
            if (testCase==3) script+=" response['outcome']['feeAtoms']='3'\n";
            if (testCase==4) script+=" response['outcome']['chainObserved']=True\n";
            script+="sys.stdout.write(json.dumps(response,sort_keys=True,separators=(',',':')))\n";
            QCOMPARE(helper.write(script),qint64(script.size()));helper.close();
            QVERIFY(helper.setPermissions(QFile::ReadOwner|QFile::WriteOwner|QFile::ExeOwner));
            const auto digest=QString::fromLatin1(QCryptographicHash::hash(script,QCryptographicHash::Sha256).toHex());
            const auto rpcPath=dir.path()+"/rpc.json";
            QFile rpcFile(rpcPath);QVERIFY(rpcFile.open(QIODevice::WriteOnly));rpcFile.write("{}");rpcFile.close();
            QVERIFY(rpcFile.setPermissions(QFile::ReadOwner|QFile::WriteOwner));
            const auto path=dir.path()+"/config.json";
            QFile config(path);QVERIFY(config.open(QIODevice::WriteOnly));
            const auto bytes=QJsonDocument(QJsonObject{{"schema","monzero-private-ltc-journal-v2"},{"refundRpcFile",rpcPath},
                {"helper",program},{"helperDigest",digest},{"tradeId",trade},{"role","native-funder"},
                {"metadataDirectory",dir.path()},{"snapshotDirectory",dir.path()},
                {"pins",QJsonArray{}},{"policy",QJsonObject{{"ltc_network","ltc-regtest"},{"xmz_confirmations",10},{"ltc_confirmations",2},{"xmz_genesis",QString(64,'b')}}}}).toJson(QJsonDocument::Compact);
            QCOMPARE(config.write(bytes),qint64(bytes.size()));config.close();
            QVERIFY(config.setPermissions(QFile::ReadOwner|QFile::WriteOwner));
            LitecoinJournalJob job;
            QVERIFY(!job.refresh());QVERIFY(job.configure(path));QVERIFY(!job.configure(path));
            QVERIFY(job.refresh());QVERIFY(!job.refresh());
            QTRY_VERIFY_WITH_TIMEOUT(!job.status().value("busy").toBool(),10000);
            QVERIFY(job.status().value("valid").toBool());
            QVERIFY(!job.reviewRefund(!retransmit)); // The review action must match the retained attempt.
            QVERIFY(job.reviewRefund(retransmit));QVERIFY(!job.reviewRefund(retransmit));
            QVERIFY(job.status().value("refundReview").toMap().isEmpty());
            QTRY_VERIFY_WITH_TIMEOUT(!job.status().value("busy").toBool(),10000);
            QVERIFY(job.status().value("valid").toBool());
            const auto review=job.status().value("refundReview").toMap();
            const auto commitment=review.value("commitment").toString();
            QVERIFY(job.status().value("refundSubmissionAvailable").toBool());
            QVERIFY(!job.submitRefund(QString(64,'0')));
            QVERIFY(!QFile::exists(program+".submitted"));
            if (testCase==5) {
                QVERIFY(rpcFile.open(QIODevice::WriteOnly|QIODevice::Truncate));rpcFile.write("{ } ");rpcFile.close();
                QVERIFY(!job.submitRefund(commitment));
                QCOMPARE(job.status().value("refundSubmission").toMap().value("state").toString(),QString("not-started"));
                QVERIFY(!QFile::exists(program+".submitted"));
            } else {
                QVERIFY(job.submitRefund(commitment));QVERIFY(!job.submitRefund(commitment));
                QVERIFY(job.status().value("refundReview").toMap().isEmpty());
                QTRY_VERIFY_WITH_TIMEOUT(!job.status().value("busy").toBool(),10000);
                QVERIFY(QFile::exists(program+".submitted"));
                QCOMPARE(job.status().value("refundSubmission").toMap().value("state").toString(),
                    testCase==0?QString("acknowledged"):QString("unknown"));
                QCOMPARE(job.status().value("valid").toBool(),testCase==0);
            }
            QVERIFY(!job.status().value("refundSubmissionAvailable").toBool());
            QVERIFY(!job.status().value("executable").toBool());
            QVERIFY(!job.submitRefund(commitment));
        }
#endif
    }
    void litecoinRefundConfirmationRejectsInvalidEvidenceAndClearsEarlierResult() {
#ifdef Q_OS_LINUX
        const QString trade="12345678-1234-4234-8234-123456789abc";
        const QJsonObject payment{{"prepared",true},{"attempted",true},{"acknowledged",true}};
        const QJsonObject recovery{{"attempted",false},{"acknowledged",false}};
        QJsonObject snapshot{{"schema","monzero-ltc-journal-status-v1"},{"tradeId",trade},
            {"quoteCommitment",QString(64,'a')},{"role","native-funder"},{"ltcNetwork","ltc-regtest"},
            {"xmzGenesis",QString(64,'b')},{"ltcAtoms","18446744073709551615"},{"xmzAtoms","18446744073709551615"},
            {"ltcPayout","fixture-ltc-payout"},{"ltcRefund","fixture-ltc-refund"},
            {"xmzPayout","fixture-xmz-payout"},{"xmzRefund","fixture-xmz-refund"},
            {"keysReady",true},{"recoveryIntentRetained",true},{"nativeClaimRetained",false},{"nativeRefundRetained",true},
            {"journalValidated",true},{"chainObserved",false},{"executable",false},
            {"nativeFunding",payment},{"litecoinRedemption",payment},{"nativePayout",payment},{"nativeRefundPayout",payment},
            {"litecoinRecovery",QJsonObject{{"cancel",recovery},{"punish",recovery}}}};
        // Synthetic helper output tests the GUI boundary, not chain or signature evidence.
        for (int testCase=0;testCase<8;++testCase) {
            QTemporaryDir dir;QVERIFY(dir.isValid());
            auto result=snapshot;
            const bool retransmit=true;
            if (!retransmit) result["nativeRefundPayout"]=QJsonObject{{"prepared",true},{"attempted",false},{"acknowledged",false}};
            const auto encoded=QJsonDocument(result).toJson(QJsonDocument::Compact).toBase64();
            const auto program=dir.path()+"/helper";
            QFile helper(program);QVERIFY(helper.open(QIODevice::WriteOnly));
            QByteArray script="#!/usr/bin/python3\nimport json,sys,base64\nr=json.load(sys.stdin)\ns=json.loads(base64.b64decode('"+encoded+"'))\n";
            script+="import hashlib\nresponse={'schema':'monzero-ltc-journal-response-v1','requestId':r['requestId'],'snapshot':s}\n";
            script+="if r['schema']=='monzero-ltc-refund-check-request-v1':\n";
            script+=" d={'schema':'monzero-ltc-native-refund-review-v1','tradeId':s['tradeId'],'quoteCommitment':s['quoteCommitment'],'journalCommitment':'c'*64,'preparedCommitment':'d'*64,'dispatchCommitment':'e'*64,'action':'retransmit','txid':'f'*64,'destination':s['xmzRefund'],'refundAtoms':str(int(s['xmzAtoms'])-2),'feeAtoms':'2','maximumFeeAtoms':'3','lockedAtoms':s['xmzAtoms'],'chainObserved':False}\n";
            script+=" c=hashlib.sha256(b'MONZERO-LTC-NATIVE-REFUND-APPROVAL-V1\\0'+json.dumps(d,sort_keys=True,separators=(',',':')).encode()).hexdigest()\n";
            script+=" response.update(schema='monzero-ltc-refund-review-response-v1',review={'details':d,'commitment':c})\n";
            script+="if r['schema']=='monzero-ltc-refund-check-request-v1':\n";
            script+=" import pathlib\n marker=pathlib.Path(__file__+'.checked')\n if marker.exists(): sys.exit(2)\n marker.write_text('checked')\n";
            script+=" response.update(schema='monzero-ltc-refund-check-response-v1',confirmation={'txid':'f'*64,'confirmations':'10','chainObserved':True,'executable':False})\n";
            if (testCase==1) script+=" response['confirmation']['txid']='0'*64\n";
            if (testCase==2) script+=" response['confirmation']['confirmations']='9'\n";
            if (testCase==3) script+=" response['confirmation']['confirmations']='010'\n";
            if (testCase==4) script+=" response['confirmation']['chainObserved']=False\n";
            if (testCase==5) script+=" response['confirmation']['executable']=True\n";
            if (testCase==6) script+=" response['confirmation']['unknownField']=True\n";
            if (testCase==7) script+=" response['review']['details']['tradeId']='different-trade'\n";
            script+="sys.stdout.write(json.dumps(response,sort_keys=True,separators=(',',':')))\n";
            QCOMPARE(helper.write(script),qint64(script.size()));helper.close();
            QVERIFY(helper.setPermissions(QFile::ReadOwner|QFile::WriteOwner|QFile::ExeOwner));
            const auto digest=QString::fromLatin1(QCryptographicHash::hash(script,QCryptographicHash::Sha256).toHex());
            const auto rpcPath=dir.path()+"/rpc.json";
            QFile rpcFile(rpcPath);QVERIFY(rpcFile.open(QIODevice::WriteOnly));rpcFile.write("{}");rpcFile.close();
            QVERIFY(rpcFile.setPermissions(QFile::ReadOwner|QFile::WriteOwner));
            const auto path=dir.path()+"/config.json";
            QFile config(path);QVERIFY(config.open(QIODevice::WriteOnly));
            const auto bytes=QJsonDocument(QJsonObject{{"schema","monzero-private-ltc-journal-v2"},{"refundRpcFile",rpcPath},
                {"helper",program},{"helperDigest",digest},{"tradeId",trade},{"role","native-funder"},
                {"metadataDirectory",dir.path()},{"snapshotDirectory",dir.path()},
                {"pins",QJsonArray{}},{"policy",QJsonObject{{"ltc_network","ltc-regtest"},{"xmz_confirmations",10},{"ltc_confirmations",2},{"xmz_genesis",QString(64,'b')}}}}).toJson(QJsonDocument::Compact);
            QCOMPARE(config.write(bytes),qint64(bytes.size()));config.close();
            QVERIFY(config.setPermissions(QFile::ReadOwner|QFile::WriteOwner));
            LitecoinJournalJob job;
            QVERIFY(!job.refresh());QVERIFY(job.configure(path));QVERIFY(!job.configure(path));
            QVERIFY(job.refresh());QVERIFY(!job.refresh());
            QTRY_VERIFY_WITH_TIMEOUT(!job.status().value("busy").toBool(),10000);
            QVERIFY(job.status().value("valid").toBool());
            QVERIFY(job.status().value("refundCheckAvailable").toBool());
            QVERIFY(job.checkRefund());QVERIFY(!job.checkRefund());
            QCOMPARE(job.status().value("refundCheckState").toString(),QString("checking"));
            QVERIFY(job.status().value("refundConfirmation").toMap().isEmpty());
            QTRY_VERIFY_WITH_TIMEOUT(!job.status().value("busy").toBool(),10000);
            QCOMPARE(job.status().value("refundCheckState").toString(),testCase==0?QString("confirmed"):QString("unverified"));
            QCOMPARE(job.status().value("valid").toBool(),testCase==0);
            if (testCase==0) {
                const auto confirmed=job.status().value("refundConfirmation").toMap();
                QCOMPARE(confirmed.value("confirmations").toString(),QString("10"));
                QVERIFY(!confirmed.value("checkedAt").toString().isEmpty());
                QVERIFY(job.checkRefund()); // A subsequent failing service must revoke the displayed result.
                QVERIFY(job.status().value("refundConfirmation").toMap().isEmpty());
                QTRY_VERIFY_WITH_TIMEOUT(!job.status().value("busy").toBool(),10000);
                QCOMPARE(job.status().value("refundCheckState").toString(),QString("unverified"));
            }
            QVERIFY(job.status().value("refundConfirmation").toMap().isEmpty());
            QVERIFY(job.status().value("refundReview").toMap().isEmpty());
            QVERIFY(!job.status().value("refundSubmissionAvailable").toBool());
            QVERIFY(!job.status().value("executable").toBool());
        }
#endif
    }
    void litecoinFundingSubmissionRequiresCurrentReviewAndKeepsUnknownOutcomes() {
#ifdef Q_OS_LINUX
        const QString trade="12345678-1234-4234-8234-123456789abc";
        const QJsonObject payment{{"prepared",true},{"attempted",true},{"acknowledged",true}};
        const QJsonObject recovery{{"attempted",false},{"acknowledged",false}};
        QJsonObject snapshot{{"schema","monzero-ltc-journal-status-v1"},{"tradeId",trade},
            {"quoteCommitment",QString(64,'a')},{"role","native-funder"},{"ltcNetwork","ltc-regtest"},
            {"xmzGenesis",QString(64,'b')},{"ltcAtoms","18446744073709551615"},{"xmzAtoms","18446744073709551613"},
            {"ltcPayout","fixture-ltc-payout"},{"ltcRefund","fixture-ltc-refund"},
            {"xmzPayout","fixture-xmz-payout"},{"xmzRefund","fixture-xmz-refund"},
            {"keysReady",true},{"recoveryIntentRetained",true},{"nativeClaimRetained",false},{"nativeRefundRetained",true},
            {"journalValidated",true},{"chainObserved",false},{"executable",false},
            {"nativeFunding",payment},{"litecoinRedemption",payment},{"nativePayout",payment},{"nativeRefundPayout",payment},
            {"litecoinRecovery",QJsonObject{{"cancel",recovery},{"punish",recovery}}}};
        // Synthetic helper output tests the GUI boundary, not chain or signature evidence.
        for (int testCase=0;testCase<6;++testCase) {
            QTemporaryDir dir;QVERIFY(dir.isValid());
            auto result=snapshot;
            const bool retransmit=false;
            if (!retransmit) result["nativeFunding"]=QJsonObject{{"prepared",true},{"attempted",false},{"acknowledged",false}};
            const auto encoded=QJsonDocument(result).toJson(QJsonDocument::Compact).toBase64();
            const auto program=dir.path()+"/helper";
            QFile helper(program);QVERIFY(helper.open(QIODevice::WriteOnly));
            QByteArray script="#!/usr/bin/python3\nimport json,sys,base64\nr=json.load(sys.stdin)\ns=json.loads(base64.b64decode('"+encoded+"'))\n";
            script+="import hashlib\nresponse={'schema':'monzero-ltc-journal-response-v1','requestId':r['requestId'],'snapshot':s}\n";
            script+="if r['schema']=='monzero-ltc-funding-review-request-v1':\n";
            script+=" d={'schema':'monzero-ltc-native-funding-review-v1','tradeId':s['tradeId'],'quoteCommitment':s['quoteCommitment'],'journalCommitment':'c'*64,'preparedCommitment':'d'*64,'dispatchCommitment':('e'*64 if r['action']=='retransmit' else None),'action':r['action'],'txid':'f'*64,'wallet':'F'*95,'account':0,'priority':1,'destination':'G'*95,'amountAtoms':s['xmzAtoms'],'feeAtoms':'2','maximumFeeAtoms':'3','totalDebitAtoms':str(int(s['xmzAtoms'])+2),'ltcContract':'rltc1'+'q'*58,'ltcAtoms':s['ltcAtoms'],'safetyBlocks':str(r['safetyBlocks']),'expiresAt':'2000000000','chainObserved':False}\n";
            script+=" c=hashlib.sha256(b'MONZERO-LTC-NATIVE-FUNDING-APPROVAL-V1\\0'+json.dumps(d,sort_keys=True,separators=(',',':')).encode()).hexdigest()\n";
            script+=" response.update(schema='monzero-ltc-funding-review-response-v1',review={'details':d,'commitment':c})\n";
            script+="if r['schema']=='monzero-ltc-funding-submit-request-v1':\n";
            script+=" assert r['safetyBlocks']==2 and r['action']=='send'\n";
            script+=" import pathlib\n pathlib.Path(__file__+'.submitted').write_text('attempted')\n";
            if (testCase==1) script+=" sys.exit(2)\n";
            script+=" s['nativeFunding']={'prepared':True,'attempted':True,'acknowledged':True}\n response.update(schema='monzero-ltc-funding-submit-response-v1',outcome={'state':'acknowledged','txid':'f'*64,'feeAtoms':'2','chainObserved':False,'executable':False})\n";
            if (testCase==2) script+=" response['outcome']['txid']='0'*64\n";
            if (testCase==3) script+=" response['outcome']['feeAtoms']='3'\n";
            if (testCase==4) script+=" response['outcome']['chainObserved']=True\n";
            script+="sys.stdout.write(json.dumps(response,sort_keys=True,separators=(',',':')))\n";
            QCOMPARE(helper.write(script),qint64(script.size()));helper.close();
            QVERIFY(helper.setPermissions(QFile::ReadOwner|QFile::WriteOwner|QFile::ExeOwner));
            const auto digest=QString::fromLatin1(QCryptographicHash::hash(script,QCryptographicHash::Sha256).toHex());
            const auto rpcPath=dir.path()+"/rpc.json";
            QFile rpcFile(rpcPath);QVERIFY(rpcFile.open(QIODevice::WriteOnly));rpcFile.write("{}");rpcFile.close();
            QVERIFY(rpcFile.setPermissions(QFile::ReadOwner|QFile::WriteOwner));
            const auto path=dir.path()+"/config.json";
            QFile config(path);QVERIFY(config.open(QIODevice::WriteOnly));
            const auto bytes=QJsonDocument(QJsonObject{{"schema","monzero-private-ltc-journal-v4"},{"fundingRpcFile",rpcPath},
                {"helper",program},{"helperDigest",digest},{"tradeId",trade},{"role","native-funder"},
                {"metadataDirectory",dir.path()},{"snapshotDirectory",dir.path()},
                {"pins",QJsonArray{}},{"policy",QJsonObject{{"ltc_network","ltc-regtest"},{"xmz_confirmations",10},{"ltc_confirmations",2},{"xmz_genesis",QString(64,'b')}}}}).toJson(QJsonDocument::Compact);
            QCOMPARE(config.write(bytes),qint64(bytes.size()));config.close();
            QVERIFY(config.setPermissions(QFile::ReadOwner|QFile::WriteOwner));
            LitecoinJournalJob job;
            QVERIFY(!job.refresh());QVERIFY(job.configure(path));QVERIFY(!job.configure(path));
            QVERIFY(job.refresh());QVERIFY(!job.refresh());
            QTRY_VERIFY_WITH_TIMEOUT(!job.status().value("busy").toBool(),10000);
            QVERIFY(job.status().value("valid").toBool());
            QVERIFY(!job.reviewFunding(!retransmit)); // The review action must match the retained attempt.
            QVERIFY(job.reviewFunding(retransmit));QVERIFY(!job.reviewFunding(retransmit));
            QVERIFY(job.status().value("fundingReview").toMap().isEmpty());
            QTRY_VERIFY_WITH_TIMEOUT(!job.status().value("busy").toBool(),10000);
            QVERIFY(job.status().value("valid").toBool());
            const auto review=job.status().value("fundingReview").toMap();
            const auto commitment=review.value("commitment").toString();
            QVERIFY(job.status().value("fundingSubmissionAvailable").toBool());
            QVERIFY(!job.submitRefund(commitment));QVERIFY(!job.submitPayout(commitment));
            QVERIFY(!job.checkRefund());QVERIFY(!job.checkPayout());
            QVERIFY(!job.status().value("refundSubmissionConfigured").toBool());
            QVERIFY(!job.submitFunding(QString(64,'0')));
            QVERIFY(!QFile::exists(program+".submitted"));
            if (testCase==5) {
                QVERIFY(rpcFile.open(QIODevice::WriteOnly|QIODevice::Truncate));rpcFile.write("{ } ");rpcFile.close();
                QVERIFY(!job.submitFunding(commitment));
                QCOMPARE(job.status().value("fundingSubmission").toMap().value("state").toString(),QString("not-started"));
                QVERIFY(!QFile::exists(program+".submitted"));
            } else {
                QVERIFY(job.submitFunding(commitment));QVERIFY(!job.submitFunding(commitment));
                QVERIFY(job.status().value("fundingReview").toMap().isEmpty());
                QTRY_VERIFY_WITH_TIMEOUT(!job.status().value("busy").toBool(),10000);
                QVERIFY(QFile::exists(program+".submitted"));
                QCOMPARE(job.status().value("fundingSubmission").toMap().value("state").toString(),
                    testCase==0?QString("acknowledged"):QString("unknown"));
                QCOMPARE(job.status().value("valid").toBool(),testCase==0);
            }
            QVERIFY(!job.status().value("fundingSubmissionAvailable").toBool());
            QVERIFY(!job.status().value("executable").toBool());
            QVERIFY(!job.submitFunding(commitment));
        }
#endif
    }
    void litecoinPayoutSubmissionRequiresCurrentReviewAndKeepsUnknownOutcomes() {
#ifdef Q_OS_LINUX
        const QString trade="12345678-1234-4234-8234-123456789abc";
        const QJsonObject payment{{"prepared",true},{"attempted",true},{"acknowledged",true}};
        const QJsonObject recovery{{"attempted",false},{"acknowledged",false}};
        QJsonObject snapshot{{"schema","monzero-ltc-journal-status-v1"},{"tradeId",trade},
            {"quoteCommitment",QString(64,'a')},{"role","litecoin-funder"},{"ltcNetwork","ltc-regtest"},
            {"xmzGenesis",QString(64,'b')},{"ltcAtoms","18446744073709551615"},{"xmzAtoms","18446744073709551615"},
            {"ltcPayout","fixture-ltc-payout"},{"ltcRefund","fixture-ltc-refund"},
            {"xmzPayout","fixture-xmz-payout"},{"xmzRefund","fixture-xmz-refund"},
            {"keysReady",true},{"recoveryIntentRetained",true},{"nativeClaimRetained",false},{"nativeRefundRetained",true},
            {"journalValidated",true},{"chainObserved",false},{"executable",false},
            {"nativeFunding",payment},{"litecoinRedemption",payment},{"nativePayout",payment},{"nativeRefundPayout",payment},
            {"litecoinRecovery",QJsonObject{{"cancel",recovery},{"refund",recovery}}}};
        // Synthetic helper output tests the GUI boundary, not chain or signature evidence.
        for (int testCase=0;testCase<6;++testCase) {
            QTemporaryDir dir;QVERIFY(dir.isValid());
            auto result=snapshot;
            const bool retransmit=false;
            if (!retransmit) result["nativePayout"]=QJsonObject{{"prepared",true},{"attempted",false},{"acknowledged",false}};
            const auto encoded=QJsonDocument(result).toJson(QJsonDocument::Compact).toBase64();
            const auto program=dir.path()+"/helper";
            QFile helper(program);QVERIFY(helper.open(QIODevice::WriteOnly));
            QByteArray script="#!/usr/bin/python3\nimport json,sys,base64\nr=json.load(sys.stdin)\ns=json.loads(base64.b64decode('"+encoded+"'))\n";
            script+="import hashlib\nresponse={'schema':'monzero-ltc-journal-response-v1','requestId':r['requestId'],'snapshot':s}\n";
            script+="if r['schema']=='monzero-ltc-payout-review-request-v1':\n";
            script+=" d={'schema':'monzero-ltc-native-payout-review-v1','tradeId':s['tradeId'],'quoteCommitment':s['quoteCommitment'],'journalCommitment':'c'*64,'preparedCommitment':'d'*64,'dispatchCommitment':('e'*64 if r['action']=='retransmit' else None),'action':r['action'],'txid':'f'*64,'destination':s['xmzPayout'],'reserveDestination':s['xmzRefund'],'reserveReturnAtoms':'7','payoutAtoms':str(int(s['xmzAtoms'])-9),'feeAtoms':'2','maximumFeeAtoms':'3','lockedAtoms':s['xmzAtoms'],'chainObserved':False}\n";
            script+=" c=hashlib.sha256(b'MONZERO-LTC-NATIVE-PAYOUT-APPROVAL-V1\\0'+json.dumps(d,sort_keys=True,separators=(',',':')).encode()).hexdigest()\n";
            script+=" response.update(schema='monzero-ltc-payout-review-response-v1',review={'details':d,'commitment':c})\n";
            script+="if r['schema']=='monzero-ltc-payout-submit-request-v1':\n";
            script+=" import pathlib\n pathlib.Path(__file__+'.submitted').write_text('attempted')\n";
            if (testCase==1) script+=" sys.exit(2)\n";
            script+=" s['nativePayout']={'prepared':True,'attempted':True,'acknowledged':True}\n response.update(schema='monzero-ltc-payout-submit-response-v1',outcome={'state':'acknowledged','txid':'f'*64,'feeAtoms':'2','chainObserved':False,'executable':False})\n";
            if (testCase==2) script+=" response['outcome']['txid']='0'*64\n";
            if (testCase==3) script+=" response['outcome']['feeAtoms']='3'\n";
            if (testCase==4) script+=" response['outcome']['chainObserved']=True\n";
            script+="sys.stdout.write(json.dumps(response,sort_keys=True,separators=(',',':')))\n";
            QCOMPARE(helper.write(script),qint64(script.size()));helper.close();
            QVERIFY(helper.setPermissions(QFile::ReadOwner|QFile::WriteOwner|QFile::ExeOwner));
            const auto digest=QString::fromLatin1(QCryptographicHash::hash(script,QCryptographicHash::Sha256).toHex());
            const auto rpcPath=dir.path()+"/rpc.json";
            QFile rpcFile(rpcPath);QVERIFY(rpcFile.open(QIODevice::WriteOnly));rpcFile.write("{}");rpcFile.close();
            QVERIFY(rpcFile.setPermissions(QFile::ReadOwner|QFile::WriteOwner));
            const auto path=dir.path()+"/config.json";
            QFile config(path);QVERIFY(config.open(QIODevice::WriteOnly));
            const auto bytes=QJsonDocument(QJsonObject{{"schema","monzero-private-ltc-journal-v3"},{"payoutRpcFile",rpcPath},
                {"helper",program},{"helperDigest",digest},{"tradeId",trade},{"role","litecoin-funder"},
                {"metadataDirectory",dir.path()},{"snapshotDirectory",dir.path()},
                {"pins",QJsonArray{}},{"policy",QJsonObject{{"ltc_network","ltc-regtest"},{"xmz_confirmations",10},{"ltc_confirmations",2},{"xmz_genesis",QString(64,'b')}}}}).toJson(QJsonDocument::Compact);
            QCOMPARE(config.write(bytes),qint64(bytes.size()));config.close();
            QVERIFY(config.setPermissions(QFile::ReadOwner|QFile::WriteOwner));
            LitecoinJournalJob job;
            QVERIFY(!job.refresh());QVERIFY(job.configure(path));QVERIFY(!job.configure(path));
            QVERIFY(job.refresh());QVERIFY(!job.refresh());
            QTRY_VERIFY_WITH_TIMEOUT(!job.status().value("busy").toBool(),10000);
            QVERIFY(job.status().value("valid").toBool());
            QVERIFY(!job.reviewPayout(!retransmit)); // The review action must match the retained attempt.
            QVERIFY(job.reviewPayout(retransmit));QVERIFY(!job.reviewPayout(retransmit));
            QVERIFY(job.status().value("payoutReview").toMap().isEmpty());
            QTRY_VERIFY_WITH_TIMEOUT(!job.status().value("busy").toBool(),10000);
            QVERIFY(job.status().value("valid").toBool());
            const auto review=job.status().value("payoutReview").toMap();
            const auto commitment=review.value("commitment").toString();
            QVERIFY(job.status().value("payoutSubmissionAvailable").toBool());
            QVERIFY(!job.submitRefund(commitment));
            QVERIFY(!job.submitPayout(QString(64,'0')));
            QVERIFY(!QFile::exists(program+".submitted"));
            if (testCase==5) {
                QVERIFY(rpcFile.open(QIODevice::WriteOnly|QIODevice::Truncate));rpcFile.write("{ } ");rpcFile.close();
                QVERIFY(!job.submitPayout(commitment));
                QCOMPARE(job.status().value("payoutSubmission").toMap().value("state").toString(),QString("not-started"));
                QVERIFY(!QFile::exists(program+".submitted"));
            } else {
                QVERIFY(job.submitPayout(commitment));QVERIFY(!job.submitPayout(commitment));
                QVERIFY(job.status().value("payoutReview").toMap().isEmpty());
                QTRY_VERIFY_WITH_TIMEOUT(!job.status().value("busy").toBool(),10000);
                QVERIFY(QFile::exists(program+".submitted"));
                QCOMPARE(job.status().value("payoutSubmission").toMap().value("state").toString(),
                    testCase==0?QString("acknowledged"):QString("unknown"));
                QCOMPARE(job.status().value("valid").toBool(),testCase==0);
            }
            QVERIFY(!job.status().value("payoutSubmissionAvailable").toBool());
            QVERIFY(!job.status().value("executable").toBool());
            QVERIFY(!job.submitPayout(commitment));
        }
#endif
    }
    void litecoinFundingConfirmationRejectsInvalidEvidenceAndClearsEarlierResult() {
#ifdef Q_OS_LINUX
        const QString trade="12345678-1234-4234-8234-123456789abc";
        const QJsonObject payment{{"prepared",true},{"attempted",true},{"acknowledged",true}};
        const QJsonObject recovery{{"attempted",false},{"acknowledged",false}};
        QJsonObject snapshot{{"schema","monzero-ltc-journal-status-v1"},{"tradeId",trade},
            {"quoteCommitment",QString(64,'a')},{"role","native-funder"},{"ltcNetwork","ltc-regtest"},
            {"xmzGenesis",QString(64,'b')},{"ltcAtoms","18446744073709551615"},{"xmzAtoms","18446744073709551613"},
            {"ltcPayout","fixture-ltc-payout"},{"ltcRefund","fixture-ltc-refund"},
            {"xmzPayout","fixture-xmz-payout"},{"xmzRefund","fixture-xmz-refund"},
            {"keysReady",true},{"recoveryIntentRetained",true},{"nativeClaimRetained",false},{"nativeRefundRetained",true},
            {"journalValidated",true},{"chainObserved",false},{"executable",false},
            {"nativeFunding",payment},{"litecoinRedemption",payment},{"nativePayout",payment},{"nativeRefundPayout",payment},
            {"litecoinRecovery",QJsonObject{{"cancel",recovery},{"punish",recovery}}}};
        // Synthetic helper output tests the GUI boundary, not chain or signature evidence.
        for (int testCase=0;testCase<8;++testCase) {
            QTemporaryDir dir;QVERIFY(dir.isValid());
            auto result=snapshot;
            const bool retransmit=true;
            if (!retransmit) result["nativeFunding"]=QJsonObject{{"prepared",true},{"attempted",false},{"acknowledged",false}};
            const auto encoded=QJsonDocument(result).toJson(QJsonDocument::Compact).toBase64();
            const auto program=dir.path()+"/helper";
            QFile helper(program);QVERIFY(helper.open(QIODevice::WriteOnly));
            QByteArray script="#!/usr/bin/python3\nimport json,sys,base64\nr=json.load(sys.stdin)\ns=json.loads(base64.b64decode('"+encoded+"'))\n";
            script+="import hashlib\nresponse={'schema':'monzero-ltc-journal-response-v1','requestId':r['requestId'],'snapshot':s}\n";
            script+="if r['schema']=='monzero-ltc-funding-check-request-v1':\n";
            script+=" d={'schema':'monzero-ltc-native-funding-review-v1','tradeId':s['tradeId'],'quoteCommitment':s['quoteCommitment'],'journalCommitment':'c'*64,'preparedCommitment':'d'*64,'dispatchCommitment':('e'*64 if r.get('action','retransmit')=='retransmit' else None),'action':r.get('action','retransmit'),'txid':'f'*64,'wallet':'F'*95,'account':0,'priority':1,'destination':'G'*95,'amountAtoms':s['xmzAtoms'],'feeAtoms':'2','maximumFeeAtoms':'3','totalDebitAtoms':str(int(s['xmzAtoms'])+2),'ltcContract':'rltc1'+'q'*58,'ltcAtoms':s['ltcAtoms'],'safetyBlocks':str(r['safetyBlocks']),'expiresAt':'2000000000','chainObserved':False}\n";
            script+=" c=hashlib.sha256(b'MONZERO-LTC-NATIVE-FUNDING-APPROVAL-V1\\0'+json.dumps(d,sort_keys=True,separators=(',',':')).encode()).hexdigest()\n";
            script+=" response.update(schema='monzero-ltc-funding-review-response-v1',review={'details':d,'commitment':c})\n";
            script+="if r['schema']=='monzero-ltc-funding-check-request-v1':\n";
            script+=" import pathlib\n marker=pathlib.Path(__file__+'.checked')\n if marker.exists(): sys.exit(2)\n marker.write_text('checked')\n";
            script+=" response.update(schema='monzero-ltc-funding-check-response-v1',confirmation={'txid':'f'*64,'confirmations':'10','chainObserved':True,'executable':False})\n";
            if (testCase==1) script+=" response['confirmation']['txid']='0'*64\n";
            if (testCase==2) script+=" response['confirmation']['confirmations']='9'\n";
            if (testCase==3) script+=" response['confirmation']['confirmations']='010'\n";
            if (testCase==4) script+=" response['confirmation']['chainObserved']=False\n";
            if (testCase==5) script+=" response['confirmation']['executable']=True\n";
            if (testCase==6) script+=" response['confirmation']['unknownField']=True\n";
            if (testCase==7) script+=" response['review']['details']['tradeId']='different-trade'\n";
            script+="sys.stdout.write(json.dumps(response,sort_keys=True,separators=(',',':')))\n";
            QCOMPARE(helper.write(script),qint64(script.size()));helper.close();
            QVERIFY(helper.setPermissions(QFile::ReadOwner|QFile::WriteOwner|QFile::ExeOwner));
            const auto digest=QString::fromLatin1(QCryptographicHash::hash(script,QCryptographicHash::Sha256).toHex());
            const auto rpcPath=dir.path()+"/rpc.json";
            QFile rpcFile(rpcPath);QVERIFY(rpcFile.open(QIODevice::WriteOnly));rpcFile.write("{}");rpcFile.close();
            QVERIFY(rpcFile.setPermissions(QFile::ReadOwner|QFile::WriteOwner));
            const auto path=dir.path()+"/config.json";
            QFile config(path);QVERIFY(config.open(QIODevice::WriteOnly));
            const auto bytes=QJsonDocument(QJsonObject{{"schema","monzero-private-ltc-journal-v4"},{"fundingRpcFile",rpcPath},
                {"helper",program},{"helperDigest",digest},{"tradeId",trade},{"role","native-funder"},
                {"metadataDirectory",dir.path()},{"snapshotDirectory",dir.path()},
                {"pins",QJsonArray{}},{"policy",QJsonObject{{"ltc_network","ltc-regtest"},{"xmz_confirmations",10},{"ltc_confirmations",2},{"xmz_genesis",QString(64,'b')}}}}).toJson(QJsonDocument::Compact);
            QCOMPARE(config.write(bytes),qint64(bytes.size()));config.close();
            QVERIFY(config.setPermissions(QFile::ReadOwner|QFile::WriteOwner));
            LitecoinJournalJob job;
            QVERIFY(!job.refresh());QVERIFY(job.configure(path));QVERIFY(!job.configure(path));
            QVERIFY(job.refresh());QVERIFY(!job.refresh());
            QTRY_VERIFY_WITH_TIMEOUT(!job.status().value("busy").toBool(),10000);
            QVERIFY(job.status().value("valid").toBool());
            QVERIFY(job.status().value("fundingCheckAvailable").toBool());
            QVERIFY(!job.checkRefund());
            QVERIFY(job.checkFunding());QVERIFY(!job.checkFunding());
            QCOMPARE(job.status().value("fundingCheckState").toString(),QString("checking"));
            QVERIFY(job.status().value("fundingConfirmation").toMap().isEmpty());
            QTRY_VERIFY_WITH_TIMEOUT(!job.status().value("busy").toBool(),10000);
            QCOMPARE(job.status().value("fundingCheckState").toString(),testCase==0?QString("confirmed"):QString("unverified"));
            QCOMPARE(job.status().value("valid").toBool(),testCase==0);
            if (testCase==0) {
                const auto confirmed=job.status().value("fundingConfirmation").toMap();
                QCOMPARE(confirmed.value("confirmations").toString(),QString("10"));
                QVERIFY(!confirmed.value("checkedAt").toString().isEmpty());
                QCOMPARE(confirmed.value("fundingAmount").toString(),QString("184467440.73709551613"));
                QCOMPARE(confirmed.value("destination").toString(),QString(95,'G'));
                QVERIFY(job.checkFunding()); // A subsequent failing service must revoke the displayed result.
                QVERIFY(job.status().value("fundingConfirmation").toMap().isEmpty());
                QTRY_VERIFY_WITH_TIMEOUT(!job.status().value("busy").toBool(),10000);
                QCOMPARE(job.status().value("fundingCheckState").toString(),QString("unverified"));
            }
            QVERIFY(job.status().value("fundingConfirmation").toMap().isEmpty());
            QVERIFY(job.status().value("fundingReview").toMap().isEmpty());
            QVERIFY(!job.status().value("fundingSubmissionAvailable").toBool());
            QVERIFY(!job.status().value("executable").toBool());
        }
#endif
    }
    void litecoinPayoutConfirmationRejectsInvalidEvidenceAndClearsEarlierResult() {
#ifdef Q_OS_LINUX
        const QString trade="12345678-1234-4234-8234-123456789abc";
        const QJsonObject payment{{"prepared",true},{"attempted",true},{"acknowledged",true}};
        const QJsonObject recovery{{"attempted",false},{"acknowledged",false}};
        QJsonObject snapshot{{"schema","monzero-ltc-journal-status-v1"},{"tradeId",trade},
            {"quoteCommitment",QString(64,'a')},{"role","litecoin-funder"},{"ltcNetwork","ltc-regtest"},
            {"xmzGenesis",QString(64,'b')},{"ltcAtoms","18446744073709551615"},{"xmzAtoms","18446744073709551615"},
            {"ltcPayout","fixture-ltc-payout"},{"ltcRefund","fixture-ltc-refund"},
            {"xmzPayout","fixture-xmz-payout"},{"xmzRefund","fixture-xmz-refund"},
            {"keysReady",true},{"recoveryIntentRetained",true},{"nativeClaimRetained",false},{"nativeRefundRetained",true},
            {"journalValidated",true},{"chainObserved",false},{"executable",false},
            {"nativeFunding",payment},{"litecoinRedemption",payment},{"nativePayout",payment},{"nativeRefundPayout",payment},
            {"litecoinRecovery",QJsonObject{{"cancel",recovery},{"refund",recovery}}}};
        // Synthetic helper output tests the GUI boundary, not chain or signature evidence.
        for (int testCase=0;testCase<8;++testCase) {
            QTemporaryDir dir;QVERIFY(dir.isValid());
            auto result=snapshot;
            const bool retransmit=true;
            if (!retransmit) result["nativePayout"]=QJsonObject{{"prepared",true},{"attempted",false},{"acknowledged",false}};
            const auto encoded=QJsonDocument(result).toJson(QJsonDocument::Compact).toBase64();
            const auto program=dir.path()+"/helper";
            QFile helper(program);QVERIFY(helper.open(QIODevice::WriteOnly));
            QByteArray script="#!/usr/bin/python3\nimport json,sys,base64\nr=json.load(sys.stdin)\ns=json.loads(base64.b64decode('"+encoded+"'))\n";
            script+="import hashlib\nresponse={'schema':'monzero-ltc-journal-response-v1','requestId':r['requestId'],'snapshot':s}\n";
            script+="if r['schema']=='monzero-ltc-payout-check-request-v1':\n";
            script+=" d={'schema':'monzero-ltc-native-payout-review-v1','tradeId':s['tradeId'],'quoteCommitment':s['quoteCommitment'],'journalCommitment':'c'*64,'preparedCommitment':'d'*64,'dispatchCommitment':'e'*64,'action':'retransmit','txid':'f'*64,'destination':s['xmzPayout'],'reserveDestination':s['xmzRefund'],'reserveReturnAtoms':'7','payoutAtoms':str(int(s['xmzAtoms'])-9),'feeAtoms':'2','maximumFeeAtoms':'3','lockedAtoms':s['xmzAtoms'],'chainObserved':False}\n";
            script+=" c=hashlib.sha256(b'MONZERO-LTC-NATIVE-PAYOUT-APPROVAL-V1\\0'+json.dumps(d,sort_keys=True,separators=(',',':')).encode()).hexdigest()\n";
            script+=" response.update(schema='monzero-ltc-payout-review-response-v1',review={'details':d,'commitment':c})\n";
            script+="if r['schema']=='monzero-ltc-payout-check-request-v1':\n";
            script+=" import pathlib\n marker=pathlib.Path(__file__+'.checked')\n if marker.exists(): sys.exit(2)\n marker.write_text('checked')\n";
            script+=" response.update(schema='monzero-ltc-payout-check-response-v1',confirmation={'txid':'f'*64,'confirmations':'10','chainObserved':True,'executable':False})\n";
            if (testCase==1) script+=" response['confirmation']['txid']='0'*64\n";
            if (testCase==2) script+=" response['confirmation']['confirmations']='9'\n";
            if (testCase==3) script+=" response['confirmation']['confirmations']='010'\n";
            if (testCase==4) script+=" response['confirmation']['chainObserved']=False\n";
            if (testCase==5) script+=" response['confirmation']['executable']=True\n";
            if (testCase==6) script+=" response['confirmation']['unknownField']=True\n";
            if (testCase==7) script+=" response['review']['details']['tradeId']='different-trade'\n";
            script+="sys.stdout.write(json.dumps(response,sort_keys=True,separators=(',',':')))\n";
            QCOMPARE(helper.write(script),qint64(script.size()));helper.close();
            QVERIFY(helper.setPermissions(QFile::ReadOwner|QFile::WriteOwner|QFile::ExeOwner));
            const auto digest=QString::fromLatin1(QCryptographicHash::hash(script,QCryptographicHash::Sha256).toHex());
            const auto rpcPath=dir.path()+"/rpc.json";
            QFile rpcFile(rpcPath);QVERIFY(rpcFile.open(QIODevice::WriteOnly));rpcFile.write("{}");rpcFile.close();
            QVERIFY(rpcFile.setPermissions(QFile::ReadOwner|QFile::WriteOwner));
            const auto path=dir.path()+"/config.json";
            QFile config(path);QVERIFY(config.open(QIODevice::WriteOnly));
            const auto bytes=QJsonDocument(QJsonObject{{"schema","monzero-private-ltc-journal-v3"},{"payoutRpcFile",rpcPath},
                {"helper",program},{"helperDigest",digest},{"tradeId",trade},{"role","litecoin-funder"},
                {"metadataDirectory",dir.path()},{"snapshotDirectory",dir.path()},
                {"pins",QJsonArray{}},{"policy",QJsonObject{{"ltc_network","ltc-regtest"},{"xmz_confirmations",10},{"ltc_confirmations",2},{"xmz_genesis",QString(64,'b')}}}}).toJson(QJsonDocument::Compact);
            QCOMPARE(config.write(bytes),qint64(bytes.size()));config.close();
            QVERIFY(config.setPermissions(QFile::ReadOwner|QFile::WriteOwner));
            LitecoinJournalJob job;
            QVERIFY(!job.refresh());QVERIFY(job.configure(path));QVERIFY(!job.configure(path));
            QVERIFY(job.refresh());QVERIFY(!job.refresh());
            QTRY_VERIFY_WITH_TIMEOUT(!job.status().value("busy").toBool(),10000);
            QVERIFY(job.status().value("valid").toBool());
            QVERIFY(job.status().value("payoutCheckAvailable").toBool());
            QVERIFY(!job.checkRefund());
            QVERIFY(job.checkPayout());QVERIFY(!job.checkPayout());
            QCOMPARE(job.status().value("payoutCheckState").toString(),QString("checking"));
            QVERIFY(job.status().value("payoutConfirmation").toMap().isEmpty());
            QTRY_VERIFY_WITH_TIMEOUT(!job.status().value("busy").toBool(),10000);
            QCOMPARE(job.status().value("payoutCheckState").toString(),testCase==0?QString("confirmed"):QString("unverified"));
            QCOMPARE(job.status().value("valid").toBool(),testCase==0);
            if (testCase==0) {
                const auto confirmed=job.status().value("payoutConfirmation").toMap();
                QCOMPARE(confirmed.value("confirmations").toString(),QString("10"));
                QVERIFY(!confirmed.value("checkedAt").toString().isEmpty());
                QCOMPARE(confirmed.value("reserveAmount").toString(),QString("0.00000000007"));
                QCOMPARE(confirmed.value("reserveDestination").toString(),QString("fixture-xmz-refund"));
                QVERIFY(job.checkPayout()); // A subsequent failing service must revoke the displayed result.
                QVERIFY(job.status().value("payoutConfirmation").toMap().isEmpty());
                QTRY_VERIFY_WITH_TIMEOUT(!job.status().value("busy").toBool(),10000);
                QCOMPARE(job.status().value("payoutCheckState").toString(),QString("unverified"));
            }
            QVERIFY(job.status().value("payoutConfirmation").toMap().isEmpty());
            QVERIFY(job.status().value("payoutReview").toMap().isEmpty());
            QVERIFY(!job.status().value("payoutSubmissionAvailable").toBool());
            QVERIFY(!job.status().value("executable").toBool());
        }
#endif
    }
    void multiCoinPreviewsAndExecutionGates() {
        DexEngine engine;
        QCOMPARE(engine.supportedPairs().size(), 8);
        const QMap<QString, int> coins{{"BTC",8},{"LTC",8},{"BCH",8},
            {"XMR",12},{"DOGE",8},{"ETH",18},{"BNB",18},{"RUNE",8}};
        for (auto it = coins.begin(); it != coins.end(); ++it) {
            const QString pair = it.key() + " / XMZ";
            const auto info = engine.marketInfo(pair);
            QVERIFY(info.value("valid").toBool());
            QCOMPARE(info.value("decimals").toInt(), it.value());
            QVERIFY(!info.value("executable").toBool());
            for (const QString &side : {QString("BUY"), QString("SELL")}) {
                const auto preview = engine.previewOrder(pair, side, "2.5000", "100", "Not estimated");
                QVERIFY2(preview.value("valid").toBool(), qPrintable(preview.value("error").toString()));
                QCOMPARE(preview.value("amount").toString(), QString("2.5"));
                QCOMPARE(preview.value("grossXmz").toString(), QString("250"));
                QCOMPARE(preview.value("settlementXmz").toString(),
                    side == "BUY" ? QString("250.0025") : QString("249.9975"));
                QVERIFY(!preview.value("executable").toBool());
            }
            const auto local = engine.createLocalOffer(pair, "SELL", "2", "100", 60);
            QVERIFY(local.value("valid").toBool());
            QVERIFY(!engine.signLocalOffer(local.value("id").toString()));
            QVERIFY(!engine.publishOffer(local.value("id").toString()));
            QVERIFY(!engine.activationReadiness(pair, {{"ready", true}, {"atomicSettlement", true},
                {"BTC", true}, {it.key(), true}}).value("ready").toBool());
            const QString tooPrecise = "1." + QString(it.value(), '0') + "1";
            QVERIFY(!engine.previewOrder(pair, "BUY", tooPrecise, "100", "unknown").value("valid").toBool());
        }
        // Amounts exceed uint64 wei and JS's exact integer range without rounding.
        auto eth = engine.previewOrder("ETH / XMZ", "SELL", "100.123456789012345678", "100", "unknown");
        QVERIFY(eth.value("valid").toBool());
        QCOMPARE(eth.value("amountAtomic").toString(), QString("100123456789012345678"));
        QCOMPARE(eth.value("amount").toString(), QString("100.123456789012345678"));
        QCOMPARE(eth.value("grossXmz").toString(), QString("10012.34567890123"));
        auto xmr = engine.previewOrder("XMR / XMZ", "BUY", "1.000000000001", "100", "unknown");
        QVERIFY(xmr.value("valid").toBool());
        QCOMPARE(xmr.value("amountAtomic").toString(), QString("1000000000001"));
        QCOMPARE(xmr.value("grossXmz").toString(), QString("100.0000000001"));
        for (const QString &invalid : {QString("0"), QString("-1"), QString("1e3"),
                QString("01"), QString("1\n" ) + "2", QString(101,'9'),
                QString("184467440737.09551616")})
            QVERIFY(!engine.previewOrder("DOGE / XMZ", "BUY", invalid, "100", "unknown").value("valid").toBool());
        QVERIFY(!engine.previewOrder("ETH / XMZ", "BUY", QString(78,'9'), "1", "unknown").value("valid").toBool());
        QVERIFY(!engine.previewOrder("ETH / XMZ", "BUY", "1000000000", "100", "unknown").value("valid").toBool());
        // Exercise the atomic range, not overprecision or gross overflow.
        auto boundary = engine.previewOrder("DOGE / XMZ", "BUY", "184467440737.09551615", "0.00000000001", "unknown");
        QVERIFY(boundary.value("valid").toBool());
        QCOMPARE(boundary.value("amountAtomic").toString(), QString("18446744073709551615"));
        boundary = engine.previewOrder("DOGE / XMZ", "BUY", "184467440737.09551616", "0.00000000001", "unknown");
        QCOMPARE(boundary.value("error").toString(), QString("Amount is zero or exceeds the chain atomic range"));
        // uint256 maximum parses, but cannot fit the existing XMZ total range.
        boundary = engine.previewOrder("ETH / XMZ", "BUY", "115792089237316195423570985008687907853269984665640564039457.584007913129639935", "0.00000000001", "unknown");
        QCOMPARE(boundary.value("error").toString(), QString("Order total is too large"));
        boundary = engine.previewOrder("ETH / XMZ", "BUY", "115792089237316195423570985008687907853269984665640564039457.584007913129639936", "0.00000000001", "unknown");
        QCOMPARE(boundary.value("error").toString(), QString("Amount is zero or exceeds the chain atomic range"));
        auto rounded = engine.previewOrder("ETH / XMZ", "BUY", "2.000000000009999999", "1", "unknown");
        QVERIFY(rounded.value("valid").toBool());
        QCOMPARE(rounded.value("grossXmz").toString(), QString("2"));
        QCOMPARE(rounded.value("grossRounding").toString(), QString("down-to-xmz-atom"));
        QVERIFY(!engine.marketInfo("ETH/XMZ").value("valid").toBool());
        QVERIFY(!engine.marketInfo("UNKNOWN / XMZ").value("valid").toBool());
    }

    void nativeQuoteAttachmentLifecycle() {
        DexEngine engine;
        QVERIFY(engine.nativeQuoteReview().isEmpty());
        QVERIFY(!engine.approveNativeQuote(QString(64, 'a')));
        QSignalSpy changed(&engine, &DexEngine::nativeQuoteReviewChanged);
        {
            NativeQuoteCoordinator coordinator("", "", "", {}, {}, {});
            QVERIFY(engine.attachNativeQuoteCoordinator(&coordinator));
            QVERIFY(!engine.attachNativeQuoteCoordinator(&coordinator));
            QVERIFY(engine.nativeQuoteReview().isEmpty());
            QVERIFY(!engine.approveNativeQuote("invalid"));
            QVERIFY(!engine.approveNativeQuote(QString(64, 'a')));
            coordinator.cancel();
        }
        QVERIFY(engine.nativeQuoteReview().isEmpty());
        QVERIFY(!engine.approveNativeQuote(QString(64, 'a')));
        QVERIFY(changed.count() >= 3);
    }
    void recoveryJobTracksSuccessCancellationAndShutdown() {
        QTemporaryDir binaries;
        const auto program=binaries.filePath("recovery-fixture");
        QVERIFY(QFile::copy(QCoreApplication::applicationFilePath(),program));
        QVERIFY(QFile::setPermissions(program,QFile::ReadOwner|QFile::WriteOwner|QFile::ExeOwner));
        QFile executable(program);
        QVERIFY(executable.open(QIODevice::ReadOnly));
        QCryptographicHash hash(QCryptographicHash::Sha256);
        QVERIFY(hash.addData(&executable));
        const auto digest=QString::fromLatin1(hash.result().toHex());
        for (int mode=0; mode<6; ++mode) {
            QTemporaryDir parent;
            SwapWalletRpcProcess owner;
            QPointer<NativeRecoveryJob> job=new NativeRecoveryJob;
            QSignalSpy completed(job,&NativeRecoveryJob::completed);
            NativeRecoveryReceiver::Expected expected{QString(64,'a'),QString(95,'A'),
                QString(64,'b'),QString(64,'c'),mode==0 ? "10" : (mode==5 ? "13" : "11")};
            connect(&owner,&SwapWalletRpcProcess::processStarted,&owner,[&] {
                QTRY_VERIFY(!owner.provisionHelperSession(expected.genesis).isEmpty());
                QVERIFY(job->start(program,digest,parent.path(),&owner,expected,mode==2 ? 50 : 1000));
                QVERIFY(owner.beginWalletOperation().isEmpty());
                if (mode==1) job->cancel();
                if (mode==3) owner.stop();
                if (mode==4) delete job.data();
            });
            QVERIFY(owner.startFresh(program,parent.path(),1,6));
            if (mode==4) QTRY_VERIFY(job.isNull());
            else {
                QTRY_COMPARE(completed.count(),1);
                QCOMPARE(completed.at(0).at(0).toBool(),mode==0);
                QCOMPARE(job->result().value("valid").toBool(),mode==0);
                QVERIFY(!job->result().value("retryAllowed").toBool());
                job->cancel();
                QCOMPARE(completed.count(),1);
            }
            const auto token=owner.beginWalletOperation();
            if (mode==0) {
                QVERIFY(!token.isEmpty());
                QVERIFY(owner.completeWalletOperation(token,true));
                owner.stop();
                QTRY_VERIFY(!job->result().value("valid").toBool());
                QCOMPARE(completed.count(),1);
            }
            else QVERIFY(token.isEmpty());
            delete job.data();
            owner.stop();
        }
    }
    void recoveryJobRejectsUnownedOrUnverifiedLaunch() {
        NativeRecoveryJob job;
        QSignalSpy completed(&job,&NativeRecoveryJob::completed);
        NativeRecoveryReceiver::Expected expected{QString(64,'a'),QString(95,'A'),
            QString(64,'b'),QString(64,'c'),"10"};
        QTemporaryDir journal;
        const auto program=QCoreApplication::applicationFilePath();
        QVERIFY(!job.start(program,QString(64,'0'),journal.path(),nullptr,expected));
        SwapWalletRpcProcess owner;
        QVERIFY(!job.start(program,QString(64,'0'),journal.path(),&owner,expected));
        QVERIFY(!job.start(program,QString(64,'0'),"relative",&owner,expected));
        QVERIFY(!job.isActive());
        QVERIFY(!job.result().value("valid").toBool());
        QVERIFY(!job.result().value("retryAllowed").toBool());
        job.cancel();
        QCOMPARE(completed.count(),0);
    }
    void backendExecutableDigestBoundary() {
        QTemporaryDir directory;
        const auto path=directory.filePath("helper");
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        const QByteArray content("disposable executable fixture");
        QCOMPARE(file.write(content),qint64(content.size()));
        file.close();
        const auto safe=QFile::ReadOwner|QFile::WriteOwner|QFile::ExeOwner;
        QVERIFY(file.setPermissions(safe));
        const auto digest=QString::fromLatin1(QCryptographicHash::hash(content,QCryptographicHash::Sha256).toHex());
        QVERIFY(BackendExecutable::matches(path,digest));
        SwapWalletRpcProcess pinOwner;
        SwapWalletSession pinned(&pinOwner,path,QString(64,'1'));
        QVERIFY(!pinned.pinHelperDigest(QString(64,'0')));
        QVERIFY(pinned.pinHelperDigest(digest));
        QVERIFY(pinned.pinHelperDigest(digest));
        QVERIFY(!pinned.pinHelperDigest(QString(64,'0')));
        QVERIFY(!BackendExecutable::matches(path,QString(64,'0')));
        SwapWalletRpcProcess owner;
        const auto entries=QDir(directory.path()).entryList(QDir::AllEntries|QDir::NoDotAndDotDot);
        QVERIFY(!owner.startFreshWithDigest(path,QString(64,'0'),directory.path(),1,2));
        QCOMPARE(QDir(directory.path()).entryList(QDir::AllEntries|QDir::NoDotAndDotDot),entries);
        QVERIFY(owner.dataDirectory().isEmpty());
        QVERIFY(!BackendExecutable::matches(path,digest.toUpper()));
        QVERIFY(!BackendExecutable::matches("relative",digest));
        QVERIFY(!BackendExecutable::matches(directory.path(),digest));
        QVERIFY(file.setPermissions(safe|QFile::WriteOther));
        QVERIFY(!BackendExecutable::matches(path,digest));
        QVERIFY(!pinned.create("12345678-1234-1234-1234-123456789abc","secret"));
        QCOMPARE(pinned.state(),SwapWalletSession::Unknown);
        QVERIFY(file.setPermissions(QFile::ReadOwner|QFile::WriteOwner));
        QVERIFY(!BackendExecutable::matches(path,digest));
        QVERIFY(file.setPermissions(safe));
        const auto link=directory.filePath("link");
        QVERIFY(QFile::link(path,link));
        QVERIFY(!BackendExecutable::matches(link,digest));
#ifdef Q_OS_LINUX
        const auto hardlink=directory.filePath("hardlink");
        QCOMPARE(::link(QFile::encodeName(path).constData(),QFile::encodeName(hardlink).constData()),0);
        QVERIFY(!BackendExecutable::matches(path,digest));
#endif
    }
    void destroyingSessionAccountsForPendingWork() {
        for (bool fee : {false,true}) {
            QTemporaryDir parent;
            SwapWalletRpcProcess owner;
            const auto program=QCoreApplication::applicationFilePath();
            auto *session=new SwapWalletSession(&owner,program,QString(64,'1'));
            DexEngine engine;
            QVERIFY(engine.attachSwapWalletSession(session));
            QSignalSpy completed(session,&SwapWalletSession::operationCompleted);
            QSignalSpy stopped(&owner,&SwapWalletRpcProcess::stopped);
            connect(&owner,&SwapWalletRpcProcess::processStarted,&owner,[&] {
                QTRY_VERIFY(!owner.provisionHelperSession(QString(64,'1')).isEmpty());
                QVERIFY(session->create("12345678-1234-1234-1234-123456789abc",fee ? "success" : "timeout"));
            });
            QVERIFY(owner.startFresh(program,parent.path(),1,6));
            if (fee) {
                QTRY_COMPARE(completed.count(),1);
                QVERIFY(session->estimateFee(session->address(),"4"));
            } else QTRY_COMPARE(session->state(),SwapWalletSession::Busy);
            const int count=completed.count();
            delete session;
            QCOMPARE(completed.count(),count);
            QVERIFY(!engine.nativeWalletStatus().value("attached").toBool());
            QVERIFY(!engine.nativeFeePreview().value("valid").toBool());
            QVERIFY(owner.beginWalletOperation().isEmpty());
            QTRY_COMPARE(stopped.count(),1);
            QVERIFY(!stopped.at(0).at(0).toBool());
        }
    }
    void sessionCancellationPreservesRecovery() {
        for (int mode : {0,1,2}) {
            QTemporaryDir parent;
            SwapWalletRpcProcess owner;
            const auto program=QCoreApplication::applicationFilePath();
            SwapWalletSession session(&owner,program,QString(64,'1'));
            DexEngine engine;
            QVERIFY(engine.attachSwapWalletSession(&session));
            QVERIFY(!engine.cancelNativeWalletOperation());
            QSignalSpy completed(&session,&SwapWalletSession::operationCompleted), stopped(&owner,&SwapWalletRpcProcess::stopped);
            QVERIFY(!session.cancelPendingOperation());
            bool cancelledFromPreview=false;
            connect(&session,&SwapWalletSession::previewChanged,&session,[&] {
                if (mode==2 && session.preview().value("valid").toBool()) {
                    cancelledFromPreview=session.cancelPendingOperation();
                }
            });
            connect(&owner,&SwapWalletRpcProcess::processStarted,&owner,[&] {
                QTRY_VERIFY(!owner.provisionHelperSession(QString(64,'1')).isEmpty());
                QVERIFY(session.create("12345678-1234-1234-1234-123456789abc",mode==0 ? "timeout" : "success"));
                if (mode==0) {
                    bool cancelled=false;
                    QVERIFY(QMetaObject::invokeMethod(&engine,"cancelNativeWalletOperation",Qt::DirectConnection,
                        Q_RETURN_ARG(bool,cancelled)));
                    QVERIFY(cancelled);
                }
            });
            QVERIFY(owner.startFresh(program,parent.path(),1,6));
            QTRY_COMPARE(completed.count(),1);
            if (mode!=0) {
                QVERIFY(completed.at(0).at(0).toBool());
                QVERIFY(!session.cancelPendingOperation());
                QVERIFY(session.estimateFee(session.address(),mode==1 ? "4" : "1"));
                if (mode==1) QVERIFY(session.cancelPendingOperation());
                QTRY_COMPARE(completed.count(),2);
            }
            QVERIFY(!completed.last().at(0).toBool());
            if (mode==2) QVERIFY(cancelledFromPreview);
            QCOMPARE(session.state(),SwapWalletSession::RecoveryRequired);
            QVERIFY(!engine.cancelNativeWalletOperation());
            QVERIFY(!engine.nativeWalletStatus().value("readyForTrading").toBool());
            QVERIFY(!session.cancelPendingOperation());
            QVERIFY(!session.preview().value("valid").toBool());
            QVERIFY(owner.beginWalletOperation().isEmpty());
            QVERIFY(!session.create("12345678-1234-1234-1234-123456789abc","success"));
            QTRY_COMPARE(stopped.count(),1);
            QVERIFY(!stopped.at(0).at(0).toBool());
        }
    }
    void walletPresentationDoesNotEnableTrading() {
        DexEngine engine;
        QVERIFY(!engine.cancelNativeWalletOperation());
        QVERIFY(!engine.requestNativeFeePreview(QString(95,'1'),"1"));
        QCOMPARE(engine.nativeWalletStatus().value("state").toString(),QString("unattached"));
        QVERIFY(!engine.attachSwapWalletSession(nullptr));
        auto *session=new SwapWalletSession(nullptr,{},{});
        SwapWalletSession other(nullptr,{},{});
        QSignalSpy changed(&engine,&DexEngine::nativeWalletStatusChanged);
        QVERIFY(engine.attachSwapWalletSession(session));
        QVERIFY(engine.attachSwapWalletSession(session));
        QVERIFY(!engine.attachSwapWalletSession(&other));
        QCOMPARE(engine.nativeWalletStatus().value("state").toString(),QString("stopped"));
        QVERIFY(!engine.nativeWalletStatus().value("readyForTrading").toBool());
        delete session;
        QCOMPARE(engine.nativeWalletStatus().value("state").toString(),QString("unattached"));
        QVERIFY(!engine.nativeFeePreview().value("valid").toBool());
        QVERIFY(changed.count()>=2);
    }
    void swapWalletSessionCoordinatesControlAndPreview() {
        for (bool failPreview : {false,true}) {
            QTemporaryDir parent;
            SwapWalletRpcProcess owner;
            const auto program=QCoreApplication::applicationFilePath();
            const auto helper=parent.filePath("pinned-helper");
            QVERIFY(QFile::copy(program,helper));
            QVERIFY(QFile::setPermissions(helper,QFile::ReadOwner|QFile::ExeOwner));
            QFile helperFile(helper);
            QVERIFY(helperFile.open(QIODevice::ReadOnly));
            QCryptographicHash helperHash(QCryptographicHash::Sha256);
            QVERIFY(helperHash.addData(&helperFile));
            SwapWalletSession session(&owner,helper,QString(64,'1'));
            QVERIFY(session.pinHelperDigest(QString::fromLatin1(helperHash.result().toHex())));
            QVERIFY(session.pinRecoveryDirectory(parent.path()));
            QVERIFY(!session.pinRecoveryDirectory("/different"));
            DexEngine engine;
            QVERIFY(engine.attachSwapWalletSession(&session));
            QSignalSpy completed(&session,&SwapWalletSession::operationCompleted), stopped(&owner,&SwapWalletRpcProcess::stopped);
            QCOMPARE(session.state(),SwapWalletSession::Unknown);
            QVERIFY(!session.create("../wallet","password"));
            QVERIFY(!session.create("12345678-1234-1234-1234-123456789abc",{}));
            QVERIFY(!session.create("12345678-1234-1234-1234-123456789abc",QByteArray(1025,'x')));
            QVERIFY(!session.create("12345678-1234-1234-1234-123456789abc",QByteArray("a\0b",3)));
            QVERIFY(!session.open("12345678-1234-1234-1234-123456789abc","password","invalid"));
            QCOMPARE(session.state(),SwapWalletSession::Unknown);
            QVERIFY(!session.estimateFee("unused","1"));
            QVERIFY(!session.close());
            connect(&owner,&SwapWalletRpcProcess::processStarted,&owner,[&] {
                QTRY_VERIFY(!owner.provisionHelperSession(QString(64,'1')).isEmpty());
                QVERIFY(session.create("12345678-1234-1234-1234-123456789abc","success"));
                QCOMPARE(session.state(),SwapWalletSession::Busy);
                QVERIFY(!session.create("12345678-1234-1234-1234-123456789abc","success"));
            });
            QVERIFY(owner.startFresh(program,parent.path(),1,6));
            QTRY_COMPARE(completed.count(),1);
            QVERIFY(completed.at(0).at(0).toBool());
            QCOMPARE(session.state(),SwapWalletSession::Open);
            QCOMPARE(engine.nativeWalletStatus().value("state").toString(),QString("open"));
            QVERIFY(engine.nativeWalletStatus().value("walletIdentityVerified").toBool());
            QVERIFY(!engine.requestNativeRecoveryCheck());
            QVERIFY(!session.pinRecoveryTarget("invalid",QString(64,'c'),"10"));
            QVERIFY(session.pinRecoveryTarget(QString(64,'b'),QString(64,'c'),"10"));
            QVERIFY(!session.pinRecoveryTarget(QString(64,'d'),QString(64,'c'),"10"));
            QVERIFY(engine.nativeRecoveryStatus().value("checkAvailable").toBool());
            QVERIFY(engine.requestNativeRecoveryCheck());
            QVERIFY(!engine.nativeRecoveryStatus().value("checkAvailable").toBool());
            QVERIFY(!engine.requestNativeRecoveryCheck());
            QVERIFY(!session.checkRecovery(QString(64,'b'),QString(64,'c'),"10"));
            QTRY_COMPARE(completed.count(),2);
            QVERIFY(completed.last().at(0).toBool());
            QVERIFY(engine.nativeRecoveryStatus().value("valid").toBool());
            QVERIFY(!engine.nativeRecoveryStatus().value("retryAllowed").toBool());
            completed.removeLast(); // Keep the existing control/preview sequence counts.
            QVERIFY(!engine.nativeWalletStatus().value("readyForTrading").toBool());
            QVERIFY(!session.address().isEmpty());
            QVERIFY(!session.open("12345678-1234-1234-1234-123456789abc","success",session.address()));
            QVERIFY(!engine.requestNativeFeePreview("invalid","1"));
            for (const auto &amount : {QString("0"),QString("-1"),QString("1e3"),QString("0.000000000001"),QString(65,'9')})
                QVERIFY(!engine.requestNativeFeePreview(session.address(),amount));
            QCOMPARE(session.state(),SwapWalletSession::Open);
            bool requested=false;
            const QString destination=session.address(), amount=failPreview ? "0.00000000002" : "0.00000000001";
            QVERIFY(QMetaObject::invokeMethod(&engine,"requestNativeFeePreview",Qt::DirectConnection,
                Q_RETURN_ARG(bool,requested),Q_ARG(QString,destination),Q_ARG(QString,amount)));
            QVERIFY(requested);
            QVERIFY(!session.close());
            QTRY_COMPARE(completed.count(),2);
            QCOMPARE(completed.at(1).at(0).toBool(),!failPreview);
            if (failPreview) {
                QCOMPARE(session.state(),SwapWalletSession::RecoveryRequired);
                QCOMPARE(engine.nativeWalletStatus().value("state").toString(),QString("recovery-required"));
                QVERIFY(!session.close());
                QVERIFY(!session.estimateFee(session.address(),"1"));
            } else {
                QCOMPARE(session.state(),SwapWalletSession::Open);
                QVERIFY(session.preview().value("valid").toBool());
                QVERIFY(engine.nativeFeePreview().value("valid").toBool());
                QCOMPARE(engine.nativeFeePreview().value("destination").toString(),destination);
                QCOMPARE(engine.nativeFeePreview().value("amountXmz").toString(),amount);
                const auto preserved=session.preview();
                QVERIFY(!session.estimateFee("invalid","1"));
                QVERIFY(!session.estimateFee(destination,"0"));
                QVERIFY(!session.estimateFee(destination,"18446744073709551616"));
                QVERIFY(!session.estimateFee(destination,"1","4294967296"));
                QVERIFY(!session.estimateFee(destination,"1","0","5"));
                QCOMPARE(session.state(),SwapWalletSession::Open);
                QCOMPARE(session.preview(),preserved);
                // Replace only the private fixture helper after successful use.
                // Neither control nor preview may invoke the replacement.
                helperFile.close();
                const auto original=parent.filePath("original-pinned-helper");
                QVERIFY(QFile::rename(helper,original));
                QFile replacement(helper);
                QVERIFY(replacement.open(QIODevice::WriteOnly));
                replacement.write("not the pinned helper");
                replacement.close();
                QVERIFY(QFile::setPermissions(helper,QFile::ReadOwner|QFile::ExeOwner));
                const int beforeReject=completed.count();
                QVERIFY(!session.close());
                QVERIFY(!session.estimateFee(destination,"1"));
                QCOMPARE(completed.count(),beforeReject);
                QCOMPARE(session.state(),SwapWalletSession::Open);
                QCOMPARE(session.preview(),preserved);
                const auto token=owner.beginWalletOperation();
                QVERIFY(!token.isEmpty());
                QVERIFY(owner.completeWalletOperation(token,true));
                QVERIFY(QFile::remove(helper));
                QVERIFY(QFile::rename(original,helper));
                QVERIFY(session.close());
                QVERIFY(!session.preview().value("valid").toBool());
                QVERIFY(!engine.nativeFeePreview().value("valid").toBool());
                QTRY_COMPARE(completed.count(),3);
                QVERIFY(completed.at(2).at(0).toBool());
                QCOMPARE(session.state(),SwapWalletSession::Closed);
                QVERIFY(session.address().isEmpty());
            }
            QTRY_COMPARE(stopped.count(),1);
            QCOMPARE(session.state(),failPreview ? SwapWalletSession::RecoveryRequired : SwapWalletSession::Stopped);
        }
    }
    void ownedFeePreviewCancellationRequiresRecovery() {
        const QString address = "FSf9UZS3uZwJ8QgRfFWTzmJ8QgRfFWTzmJ8QgRfFWTzmJ7suhUXwdrDJ8QgRfFWTzmJ8QgRfFWTzmJ8QgRfFWTzmCYGLw3H";
        for (int mode : {0,1,2,3}) {
            QTemporaryDir parent;
            SwapWalletRpcProcess owner;
            NativeFeePreviewController controller;
            QPointer<NativeFeePreviewJob> job = new NativeFeePreviewJob(&controller);
            const NativeFeePreviewReceiver::Expected expected{address,address,mode<2 ? "4" : "1","0","1",QString(64,'1')};
            const auto program = QCoreApplication::applicationFilePath();
            QSignalSpy complete(job,&NativeFeePreviewJob::completed), stopped(&owner,&SwapWalletRpcProcess::stopped);
            QString replacement;
            bool reacted = false;
            connect(&controller,&NativeFeePreviewController::previewChanged,&controller,[&] {
                if (mode<2 || reacted || !controller.preview().value("valid").toBool()) return;
                reacted = true;
                if (mode==2) job->cancel();
                else replacement = controller.begin(expected,1000);
            });
            connect(&owner,&SwapWalletRpcProcess::processStarted,&owner,[&] {
                QTRY_VERIFY(!owner.provisionHelperSession(expected.genesis).isEmpty());
                QVERIFY(job->startWithOwner(program,&owner,expected,1000));
                if (mode<2) QTimer::singleShot(0,&controller,[&] {
                    if (mode==0) job->cancel();
                    else delete job.data();
                });
            });
            QVERIFY(owner.startFresh(program,parent.path(),1,6));
            if (mode==1) QTRY_VERIFY(job.isNull());
            else {
                QTRY_COMPARE(complete.count(),1);
                QVERIFY(!complete.at(0).at(0).toBool());
            }
            QVERIFY(owner.beginWalletOperation().isEmpty());
            QVERIFY(!controller.preview().value("valid").toBool());
            if (mode==3) {
                QVERIFY(!replacement.isEmpty());
                QVERIFY(controller.pendingTimeMs(replacement)>0);
            }
            QTRY_COMPARE(stopped.count(),1);
            QVERIFY(!stopped.at(0).at(0).toBool());
            delete job.data();
        }
    }
    void ownedFeePreviewSerializesWalletOperations() {
        const QString address = "FSf9UZS3uZwJ8QgRfFWTzmJ8QgRfFWTzmJ8QgRfFWTzmJ7suhUXwdrDJ8QgRfFWTzmJ8QgRfFWTzmJ8QgRfFWTzmCYGLw3H";
        for (const auto &amount : {QString("1"),QString("2"),QString("4")}) {
            QTemporaryDir parent;
            SwapWalletRpcProcess owner;
            NativeFeePreviewController controller;
            NativeFeePreviewJob job(&controller), competing(&controller);
            const NativeFeePreviewReceiver::Expected expected{address,address,amount,"0","1",QString(64,'1')};
            const auto program = QCoreApplication::applicationFilePath();
            QSignalSpy complete(&job,&NativeFeePreviewJob::completed), stopped(&owner,&SwapWalletRpcProcess::stopped);
            QVERIFY(!job.startWithOwner(program,nullptr,expected));
            connect(&owner,&SwapWalletRpcProcess::processStarted,&owner,[&] {
                QTRY_VERIFY(!owner.provisionHelperSession(expected.genesis).isEmpty());
                QVERIFY(job.startWithOwner(program,&owner,expected,amount=="4" ? 50 : 1000));
                QVERIFY(owner.beginWalletOperation().isEmpty());
                QVERIFY(!competing.startWithOwner(program,&owner,expected));
            });
            QVERIFY(owner.startFresh(program,parent.path(),1,6));
            QTRY_COMPARE(complete.count(),1);
            QCOMPARE(complete.at(0).at(0).toBool(),amount=="1");
            QCOMPARE(controller.preview().value("valid").toBool(),amount=="1");
            const auto token = owner.beginWalletOperation();
            QCOMPARE(token.isEmpty(),amount!="1");
            if (!token.isEmpty()) QVERIFY(owner.completeWalletOperation(token,true));
            QTRY_COMPARE(stopped.count(),1);
            QCOMPARE(stopped.at(0).at(0).toBool(),amount=="1");
        }
    }
    void walletControlDispatchAccountsForReplies() {
        for (const auto &mode : {QByteArray("success"),QByteArray("wrong-id"),QByteArray("extra"),QByteArray("timeout")}) {
            QTemporaryDir parent;
            QFile session(parent.filePath("private-session"));
            QVERIFY(session.open(QIODevice::WriteOnly));
            session.write("fixture"); session.close();
            SwapWalletRpcProcess owner;
            NativeWalletControlJob job(&owner);
            QSignalSpy complete(&job,&NativeWalletControlJob::completed), stopped(&owner,&SwapWalletRpcProcess::stopped);
            const auto program = QCoreApplication::applicationFilePath();
            connect(&owner,&SwapWalletRpcProcess::processStarted,&owner,[&] {
                QVERIFY(!job.start(program,session.fileName(),"create","12345678-1234-1234-1234-123456789abc",mode,{}));
                QString ownedSession;
                QTRY_VERIFY(!(ownedSession = owner.provisionHelperSession(QString(64,'1'))).isEmpty());
                QCOMPARE(owner.provisionHelperSession(QString(64,'1')),ownedSession);
                QVERIFY(owner.provisionHelperSession(QString(64,'2')).isEmpty());
                QVERIFY(job.start(program,ownedSession,"create","12345678-1234-1234-1234-123456789abc",mode,{},mode == "timeout" ? 50 : 1000));
                QVERIFY(!job.start(program,session.fileName(),"create","12345678-1234-1234-1234-123456789abc",mode,{}));
            });
            QVERIFY(owner.startFresh(program,parent.path(),1,6));
            QTRY_COMPARE(complete.count(),1);
            QCOMPARE(complete.at(0).at(0).toBool(),mode == "success");
            QCOMPARE(job.result().isEmpty(),mode != "success");
            QTRY_COMPARE(stopped.count(),1);
            QCOMPARE(stopped.at(0).at(0).toBool(),mode == "success");
        }
    }
    void walletOperationAvailabilityNotificationsAreQueued() {
        QTemporaryDir parent;SwapWalletRpcProcess owner;
        QSignalSpy changes(&owner,&SwapWalletRpcProcess::availabilityChanged),stopped(&owner,&SwapWalletRpcProcess::stopped);
        bool checked=false;
        connect(&owner,&SwapWalletRpcProcess::processStarted,&owner,[&]{
            QVERIFY(owner.walletOperationAvailable());const auto token=owner.beginWalletOperation();QVERIFY(!token.isEmpty());
            QVERIFY(!owner.walletOperationAvailable());QVERIFY(changes.isEmpty());
            QVERIFY(owner.completeWalletOperation(token,true));QVERIFY(owner.walletOperationAvailable());QVERIFY(changes.isEmpty());checked=true;
        });
        QVERIFY(owner.startFresh(QCoreApplication::applicationFilePath(),parent.path(),1,6));
        QTRY_VERIFY(checked);QTRY_VERIFY(changes.count()>=2);
        QTRY_COMPARE(stopped.count(),1);QVERIFY(!owner.walletOperationAvailable());
    }
    void bchNativeSessionRequiresLiveOwnedService() {
        for (int mode : {0,1,2}) {
            QTemporaryDir parent;
            SwapWalletRpcProcess owner;
            QVERIFY(owner.provisionBchNativeSession().isEmpty());
            QVERIFY(!owner.ownsBchNativeSession(parent.filePath("external")));
            QString descriptor;
            connect(&owner,&SwapWalletRpcProcess::processStarted,&owner,[&] {
                QTRY_VERIFY(!(descriptor=owner.provisionBchNativeSession()).isEmpty());
                QVERIFY(owner.ownsBchNativeSession(descriptor));
                QCOMPARE(owner.provisionBchNativeSession(),descriptor);
                QFile file(descriptor);QVERIFY(file.open(QIODevice::ReadOnly));
                const auto object=QJsonDocument::fromJson(file.readAll()).object();file.close();
                QCOMPARE(object.size(),4);
                QCOMPARE(object.value("schema").toString(),QString("monzero-private-bch-native-rpc-v1"));
                QCOMPARE(object.value("daemonPort").toInt(),1);
                QCOMPARE(object.value("walletPort").toInt(),6);
                QCOMPARE(object.value("loginFile").toString(),owner.loginFile());
                const auto token=owner.beginWalletOperation();QVERIFY(!token.isEmpty());
                QVERIFY(owner.provisionBchNativeSession().isEmpty());
                QVERIFY(owner.ownsBchNativeSession(descriptor));
                if (mode==1) {
                    QVERIFY(!owner.completeWalletOperation(token,false));
                    QVERIFY(!owner.ownsBchNativeSession(descriptor));
                } else {
                    QVERIFY(owner.completeWalletOperation(token,true));
                    if (mode==2) {
                        QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
                        file.write("{}");file.close();
                        QVERIFY(!owner.ownsBchNativeSession(descriptor));
                        QVERIFY(owner.provisionBchNativeSession().isEmpty());
                    }
                }
                if (mode==2) {
                    owner.stop();
                    QVERIFY(!owner.ownsBchNativeSession(descriptor));
                }
            });
            QSignalSpy stopped(&owner,&SwapWalletRpcProcess::stopped);
            QVERIFY(owner.startFresh(QCoreApplication::applicationFilePath(),parent.path(),1,6));
            QTRY_COMPARE(stopped.count(),1);
            QVERIFY(!descriptor.isEmpty());
            QVERIFY(!owner.ownsBchNativeSession(descriptor));
            QVERIFY(owner.provisionBchNativeSession().isEmpty());
            QVERIFY(!QFileInfo::exists(descriptor));
            QVERIFY(!QFileInfo::exists(owner.loginFile()));
            QCOMPARE(stopped.at(0).at(0).toBool(),mode==0);
        }
    }
    void unfinishedWalletOperationPreventsCleanRestart() {
        for (int mode : {0,1,2}) {
            QTemporaryDir parent;
            SwapWalletRpcProcess service;
            QVERIFY(service.beginWalletOperation().isEmpty());
            QString token;
            connect(&service,&SwapWalletRpcProcess::processStarted,&service,[&] {
                token = service.beginWalletOperation();
                QVERIFY(!token.isEmpty());
                QVERIFY(service.beginWalletOperation().isEmpty());
                QVERIFY(!service.completeWalletOperation("obsolete",true));
                if (mode == 1) {
                    QVERIFY(!service.completeWalletOperation(token,false));
                    QVERIFY(service.beginWalletOperation().isEmpty());
                    QVERIFY(!service.completeWalletOperation(token,true));
                }
                if (mode == 2) {
                    QVERIFY(service.completeWalletOperation(token,true));
                    const auto next = service.beginWalletOperation();
                    QVERIFY(!next.isEmpty());
                    QVERIFY(!service.completeWalletOperation(token,true));
                    QVERIFY(service.completeWalletOperation(next,true));
                }
            });
            QSignalSpy stopped(&service,&SwapWalletRpcProcess::stopped);
            QVERIFY(service.startFresh(QCoreApplication::applicationFilePath(),parent.path(),1,2));
            QTRY_COMPARE(stopped.count(),1);
            QVERIFY(!token.isEmpty());
            QCOMPARE(stopped.at(0).at(0).toBool(),mode == 2);
            QVERIFY(!service.completeWalletOperation(token,true));
            QFile state(QDir(service.dataDirectory()).filePath("service.state"));
            QVERIFY(state.open(QIODevice::ReadOnly));
            QCOMPARE(state.readAll(),mode == 2 ? QByteArray("monzero-swap-rpc-v1\nstopped\n")
                : QByteArray("monzero-swap-rpc-v1\nrecovery-required\n"));
        }
    }
    void unsuccessfulRpcRunCannotResumeClean() {
        for (quint16 port : {quint16(3),quint16(4)}) {
            QTemporaryDir parent;
            SwapWalletRpcProcess service;
            QSignalSpy stopped(&service,&SwapWalletRpcProcess::stopped);
            const auto program = QCoreApplication::applicationFilePath();
            QVERIFY(service.startFresh(program,parent.path(),1,port));
            QTRY_COMPARE(stopped.count(),1);
            QVERIFY(!stopped.at(0).at(0).toBool());
            QFile state(QDir(service.dataDirectory()).filePath("service.state"));
            QVERIFY(state.open(QIODevice::ReadOnly));
            QCOMPARE(state.readAll(),QByteArray("monzero-swap-rpc-v1\nrecovery-required\n"));
            QVERIFY(QFileInfo::exists(QDir(service.dataDirectory()).filePath("wallets/retained-marker")));
            QCOMPARE(QFileInfo::exists(service.loginFile()),port == 4);
            SwapWalletRpcProcess refused;
            QVERIFY(!refused.resumeClean(program,service.dataDirectory(),1,2));
        }
    }
    void rpcCleanRestartRequiresStateAndLock() {
        QTemporaryDir parent;
        const auto program = parent.filePath("restart-helper");
        QVERIFY(QFile::copy(QCoreApplication::applicationFilePath(),program));
        QVERIFY(QFile::setPermissions(program,QFile::ReadOwner|QFile::ExeOwner));
        QFile executable(program);
        QVERIFY(executable.open(QIODevice::ReadOnly));
        QCryptographicHash hash(QCryptographicHash::Sha256);
        QVERIFY(hash.addData(&executable));
        const auto digest=QString::fromLatin1(hash.result().toHex());
        SwapWalletRpcProcess first;
        QSignalSpy finished(&first,&SwapWalletRpcProcess::stopped);
        QVERIFY(first.startFresh(program,parent.path(),1,2));
        QTRY_COMPARE(finished.count(),1);
        const auto directory = first.dataDirectory();
        QLockFile competing(QDir(directory).filePath("service.lock"));
        QVERIFY(competing.tryLock(0));
        SwapWalletRpcProcess next;
        QVERIFY(!next.resumeCleanWithDigest(program,digest,directory,1,2));
        competing.unlock();
        QFile state(QDir(directory).filePath("service.state"));
        QVERIFY(state.open(QIODevice::WriteOnly));
        state.write("monzero-swap-rpc-v1\nactive\n");
        state.close();
        QVERIFY(!next.resumeCleanWithDigest(program,digest,directory,1,2));
        QVERIFY(state.open(QIODevice::WriteOnly));
        state.write("monzero-swap-rpc-v1\nstopped\n");
        state.close();
        QSignalSpy resumed(&next,&SwapWalletRpcProcess::stopped);
        QVERIFY(!next.resumeCleanWithDigest(program,QString(64,'0'),directory,1,2));
        QVERIFY(state.open(QIODevice::ReadOnly));
        QCOMPARE(state.readAll(),QByteArray("monzero-swap-rpc-v1\nstopped\n"));
        state.close();
        QVERIFY(next.dataDirectory().isEmpty());
        QVERIFY(next.resumeCleanWithDigest(program,digest,directory,1,2));
        QCOMPARE(next.dataDirectory(),directory);
        QTRY_COMPARE(resumed.count(),1);
        QVERIFY(resumed.at(0).at(0).toBool());
    }
    void separateRpcProcessRetainsWalletData() {
        QTemporaryDir parent;
        QVERIFY(parent.isValid());
        SwapWalletRpcProcess service;
        QSignalSpy stopped(&service,&SwapWalletRpcProcess::stopped);
        const auto program = QCoreApplication::applicationFilePath();
        QVERIFY(!service.startFresh(program,parent.path(),0,2));
        QVERIFY(!service.startFresh(program,parent.path(),2,2));
        QVERIFY(!service.startFresh(program,"relative",1,2));
        QFile executable(program);
        QVERIFY(executable.open(QIODevice::ReadOnly));
        QCryptographicHash hash(QCryptographicHash::Sha256);
        QVERIFY(hash.addData(&executable));
        // Fixture-only expected hash, not a production provenance mechanism.
        const auto digest=QString::fromLatin1(hash.result().toHex());
        const auto installed=parent.filePath("verified-test-helper");
        QVERIFY(QFile::copy(program,installed));
        QVERIFY(QFile::setPermissions(installed,QFile::ReadOwner|QFile::ExeOwner));
        QVERIFY(service.startFreshWithDigest(installed,digest,parent.path(),1,2));
        QVERIFY(service.dataDirectory() != parent.path());
        QVERIFY(!service.startFresh(program,parent.path(),1,2));
        QTRY_COMPARE(stopped.count(),1);
        QVERIFY(stopped.at(0).at(0).toBool());
        QVERIFY(!QFileInfo::exists(service.loginFile()));
        QFile marker(QDir(service.dataDirectory()).filePath("wallets/retained-marker"));
        QVERIFY(marker.open(QIODevice::ReadOnly));
        QCOMPARE(marker.readAll(),QByteArray("disposable-wallet-marker"));
        service.stop();
        QCOMPARE(stopped.count(),1);
    }
    void destroyingJobCancelsOnlyItsPreview() {
        const QString address = "FSf9UZS3uZwJ8QgRfFWTzmJ8QgRfFWTzmJ8QgRfFWTzmJ7suhUXwdrDJ8QgRfFWTzmJ8QgRfFWTzmJ8QgRfFWTzmCYGLw3H";
        NativeFeePreviewReceiver::Expected expected{address,address,"4","0","1",QString(64,'1')};
        NativeFeePreviewController controller;
        QSignalSpy changed(&controller,&NativeFeePreviewController::previewChanged);
        auto *job = new NativeFeePreviewJob(&controller);
        QVERIFY(job->start(QCoreApplication::applicationFilePath(),expected,3000));
        const int before = changed.count();
        delete job;
        QCOMPARE(changed.count(),before+1);
        QVERIFY(!controller.preview().value("valid").toBool());
        job = new NativeFeePreviewJob(&controller);
        QVERIFY(job->start(QCoreApplication::applicationFilePath(),expected,3000));
        const auto newer = controller.begin(expected,3000);
        QVERIFY(!newer.isEmpty());
        const int after = changed.count();
        delete job;
        QCOMPARE(changed.count(),after);
        QVERIFY(controller.pendingTimeMs(newer)>0);
        controller.cancel();
        expected.amountAtoms = "1";
        job = new NativeFeePreviewJob(&controller);
        QSignalSpy finished(job,&NativeFeePreviewJob::completed);
        QVERIFY(job->start(QCoreApplication::applicationFilePath(),expected,3000));
        QTRY_COMPARE(finished.count(),1);
        QVERIFY(controller.preview().value("valid").toBool());
        bool attempted = false;
        auto connection = connect(&controller,&NativeFeePreviewController::previewChanged,&controller,[&] {
            attempted = true;
            QVERIFY(!job->start(QCoreApplication::applicationFilePath(),expected,3000));
        });
        delete job;
        disconnect(connection);
        QVERIFY(attempted);
        QVERIFY(!controller.preview().value("valid").toBool());
    }
    void nativeFeeSessionLaunch() {
        const QString address = "FSf9UZS3uZwJ8QgRfFWTzmJ8QgRfFWTzmJ8QgRfFWTzmJ7suhUXwdrDJ8QgRfFWTzmJ8QgRfFWTzmJ8QgRfFWTzmCYGLw3H";
        NativeFeePreviewReceiver::Expected expected{address,address,"7","0","1",QString(64,'1')};
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        QFile session(directory.filePath("session with spaces.json"));
        QVERIFY(session.open(QIODevice::WriteOnly));
        session.write("controlled-session-marker");
        session.close();
        NativeFeePreviewController controller;
        NativeFeePreviewJob job(&controller);
        QSignalSpy finished(&job,&NativeFeePreviewJob::completed);
        const auto program = QCoreApplication::applicationFilePath();
        QVERIFY(!job.startWithSession(program,{},expected));
        QVERIFY(!job.startWithSession(program,"relative.json",expected));
        QVERIFY(!job.startWithSession(program,directory.path(),expected));
        QVERIFY(!job.startWithSession(program,directory.filePath("missing"),expected));
        QVERIFY(QFile::link(session.fileName(),directory.filePath("link")));
        QVERIFY(!job.startWithSession(program,directory.filePath("link"),expected));
        QCOMPARE(finished.count(),0);
        QVERIFY(job.startWithSession(program,session.fileName(),expected,3000));
        QTRY_COMPARE(finished.count(),1);
        QVERIFY(finished.at(0).at(0).toBool());
        QVERIFY(controller.preview().value("valid").toBool());
        QVERIFY(!controller.preview().value("executable").toBool());
    }
    void expiredRequestDoesNotLaunchHelper() {
        const QString address = "FSf9UZS3uZwJ8QgRfFWTzmJ8QgRfFWTzmJ8QgRfFWTzmJ7suhUXwdrDJ8QgRfFWTzmJ8QgRfFWTzmJ8QgRfFWTzmCYGLw3H";
        NativeFeePreviewReceiver::Expected expected{address,address,"1","0","1",QString(64,'1')};
        NativeFeePreviewController controller;
        NativeFeePreviewJob job(&controller);
        bool delayed = false;
        connect(&controller,&NativeFeePreviewController::previewChanged,&job,[&] {
            if (delayed) return;
            delayed = true;
            QThread::msleep(20); // Simulate a slow synchronous UI callback, without processing timers.
        });
        QSignalSpy finished(&job,&NativeFeePreviewJob::completed);
        QVERIFY(!job.start(QCoreApplication::applicationFilePath(),expected,1));
        QCOMPARE(finished.count(),1);
        QVERIFY(!finished.at(0).at(0).toBool());
        QVERIFY(!controller.preview().value("valid").toBool());
        QCOMPARE(controller.pendingTimeMs("obsolete"),0);
    }
    void nativeFeePreviewProcessTransport() {
        const QString address = "FSf9UZS3uZwJ8QgRfFWTzmJ8QgRfFWTzmJ8QgRfFWTzmJ7suhUXwdrDJ8QgRfFWTzmJ8QgRfFWTzmJ8QgRfFWTzmCYGLw3H";
        for (const auto &mode : {QString("1"),QString("2"),QString("3"),QString("4"),QString("5"),QString("6")}) {
            NativeFeePreviewReceiver::Expected expected{address,address,mode,"0","1",QString(64,'1')};
            NativeFeePreviewController controller;
            NativeFeePreviewJob job(&controller);
            QSignalSpy finished(&job,&NativeFeePreviewJob::completed);
            bool attempted = false;
            connect(&controller,&NativeFeePreviewController::previewChanged,&job,[&] {
                if (attempted) return;
                attempted = true;
                QVERIFY(!job.start(QCoreApplication::applicationFilePath(),expected));
            });
            QVERIFY(job.start(QCoreApplication::applicationFilePath(),expected,mode == "4" ? 200 : 3000));
            QVERIFY(!job.start(QCoreApplication::applicationFilePath(),expected));
            QTRY_COMPARE(finished.count(),1);
            QCOMPARE(finished.at(0).at(0).toBool(),mode == "1");
            QCOMPARE(controller.preview().value("valid").toBool(),mode == "1");
            QVERIFY(!controller.preview().value("executable").toBool());
        }
    }
    void oldProcessCannotCancelNewPreview() {
        const QString address = "FSf9UZS3uZwJ8QgRfFWTzmJ8QgRfFWTzmJ8QgRfFWTzmJ7suhUXwdrDJ8QgRfFWTzmJ8QgRfFWTzmJ8QgRfFWTzmCYGLw3H";
        NativeFeePreviewReceiver::Expected expected{address,address,"4","0","1",QString(64,'1')};
        NativeFeePreviewController controller;
        NativeFeePreviewJob old(&controller), newer(&controller);
        QSignalSpy oldDone(&old,&NativeFeePreviewJob::completed), newDone(&newer,&NativeFeePreviewJob::completed);
        QVERIFY(old.start(QCoreApplication::applicationFilePath(),expected,300));
        expected.amountAtoms = "1";
        QVERIFY(newer.start(QCoreApplication::applicationFilePath(),expected,3000));
        QTRY_COMPARE(newDone.count(),1);
        QVERIFY(newDone.at(0).at(0).toBool());
        QTRY_COMPARE(oldDone.count(),1);
        QVERIFY(!oldDone.at(0).at(0).toBool());
        QVERIFY(controller.preview().value("valid").toBool());
        QCOMPARE(controller.preview().value("amountAtoms").toString(),QString("1"));
    }
    void nativeFeePreviewControllerExpires() {
        const QString address = "FSf9UZS3uZwJ8QgRfFWTzmJ8QgRfFWTzmJ8QgRfFWTzmJ7suhUXwdrDJ8QgRfFWTzmJ8QgRfFWTzmJ8QgRfFWTzmCYGLw3H";
        NativeFeePreviewReceiver::Expected expected{address,address,"100000000000","0","1",QString(64,'1')};
        DexEngine engine;
        auto &controller = *engine.feePreviewController();
        QSignalSpy exposed(&engine, &DexEngine::nativeFeePreviewChanged);
        QSignalSpy changed(&controller, &NativeFeePreviewController::previewChanged);
        const auto id = controller.begin(expected,100);
        QJsonObject object{{"schema","monzero-native-fee-preview-v1"},{"requestId",id},
            {"source","native-nonrelayed-construction"},{"executable",false},
            {"wallet",address},{"destination",address},{"amountAtoms",expected.amountAtoms},
            {"feeAtoms","250000000"},{"weight","2000"},{"account","0"},{"priority","1"},
            {"genesis",expected.genesis},{"tipHash",QString(64,'2')},{"tipHeight","100"}};
        QVERIFY(controller.accept(id,QJsonDocument(object).toJson(QJsonDocument::Compact)).value("valid").toBool());
        QCOMPARE(changed.count(),2);
        QVERIFY(engine.nativeFeePreview().value("valid").toBool());
        QTRY_COMPARE(changed.count(),3);
        QVERIFY(!controller.preview().value("valid").toBool());
        QVERIFY(!controller.preview().contains("feeAtoms"));
        QVERIFY(!engine.nativeFeePreview().value("valid").toBool());
        QCOMPARE(exposed.count(),changed.count());
        controller.begin(expected,10);
        controller.cancel();
        const int cancelled = changed.count();
        QTest::qWait(30);
        QCOMPARE(changed.count(),cancelled);
        QVERIFY(!controller.preview().value("valid").toBool());
        const auto obsolete = controller.begin(expected);
        const auto newest = controller.begin(expected);
        const int awaiting = changed.count();
        QVERIFY(!controller.accept(obsolete,"invalid old response").value("valid").toBool());
        QCOMPARE(changed.count(),awaiting);
        object["requestId"] = newest;
        QVERIFY(controller.accept(newest,QJsonDocument(object).toJson(QJsonDocument::Compact)).value("valid").toBool());
        const int displaying = changed.count();
        QVERIFY(!controller.accept(obsolete,"invalid old response").value("valid").toBool());
        QCOMPARE(changed.count(),displaying);
        QVERIFY(controller.preview().value("valid").toBool());
        QCOMPARE(controller.preview().value("requestId").toString(),newest);
        QVERIFY(!controller.cancelRequest(obsolete));
        QVERIFY(controller.preview().value("valid").toBool());
        QVERIFY(controller.cancelRequest(newest));
        QVERIFY(!controller.preview().value("valid").toBool());
        auto *owned = new NativeFeePreviewController;
        owned->begin(expected,10);
        delete owned;
        QTest::qWait(20); // Destroying a pending controller must cancel its owned timer.
    }
    void nativeFeePreviewReceiver() {
        const QString address = "FSf9UZS3uZwJ8QgRfFWTzmJ8QgRfFWTzmJ8QgRfFWTzmJ7suhUXwdrDJ8QgRfFWTzmJ8QgRfFWTzmJ8QgRfFWTzmCYGLw3H";
        NativeFeePreviewReceiver::Expected expected{address,address,"9007199254740993","0","1",QString(64,'1')};
        NativeFeePreviewReceiver receiver;
        const auto payload = [&](const QString &id) {
            return QJsonObject{{"schema","monzero-native-fee-preview-v1"},{"requestId",id},
                {"source","native-nonrelayed-construction"},{"executable",false},
                {"wallet",address},{"destination",address},{"amountAtoms",expected.amountAtoms},
                {"feeAtoms","250000000"},{"weight","2000"},{"account","0"},{"priority","1"},
                {"genesis",expected.genesis},{"tipHash",QString(64,'2')},{"tipHeight","100"}};
        };
        const auto encode = [](const QJsonObject &object) { return QJsonDocument(object).toJson(QJsonDocument::Compact); };
        const auto id = receiver.begin(expected);
        QVERIFY(!id.isEmpty());
        const auto bytes = encode(payload(id));
        const auto accepted = receiver.accept(bytes);
        QVERIFY(accepted.value("valid").toBool());
        QCOMPARE(accepted.value("amountAtoms").toString(), expected.amountAtoms);
        QCOMPARE(accepted.value("feeXmz").toString(), QString("0.0025"));
        QVERIFY(!accepted.value("executable").toBool());
        QVERIFY(!accepted.value("transportAuthenticated").toBool());
        QVERIFY(receiver.current().value("valid").toBool());
        QVERIFY(!receiver.accept(bytes).value("valid").toBool());
        QVERIFY(!receiver.current().value("valid").toBool());
        auto large = payload(receiver.begin(expected));
        large["feeAtoms"] = "9007199254740995";
        const auto exactLarge = receiver.accept(encode(large));
        QVERIFY(exactLarge.value("valid").toBool());
        QCOMPARE(exactLarge.value("feeXmz").toString(), QString("90071.99254740995"));
        const QList<QPair<QString,QJsonValue>> changes{
            {"requestId","wrong"},{"wallet","wrong"},{"destination","wrong"},
            {"genesis",QString(64,'3')},{"account","1"},{"priority","2"},
            {"amountAtoms",1.0},{"feeAtoms",1.0},{"feeAtoms","025000000"},
            {"feeAtoms","18446744073709551615"},{"feeAtoms","0"},{"weight","0"},
            {"tipHeight","-1"},{"tipHash","bad"},{"executable",true},
            {"executable","false"},{"password","secret"},{"schema","wrong"}
        };
        for (const auto &change : changes) {
            auto object = payload(receiver.begin(expected));
            object[change.first] = change.second;
            QVERIFY(!receiver.accept(encode(object)).value("valid").toBool());
        }
        auto duplicate = encode(payload(receiver.begin(expected)));
        duplicate.chop(1);
        duplicate += ",\"feeAtoms\":\"250000000\"}";
        QVERIFY(!receiver.accept(duplicate).value("valid").toBool());
        auto escaped = encode(payload(receiver.begin(expected)));
        escaped.chop(1);
        escaped += ",\"fee\\u0041toms\":\"250000000\"}";
        QVERIFY(!receiver.accept(escaped).value("valid").toBool());
        auto expired = encode(payload(receiver.begin(expected,1)));
        QTest::qWait(5);
        QVERIFY(!receiver.accept(expired).value("valid").toBool());
        auto shortLived = encode(payload(receiver.begin(expected,100)));
        QVERIFY(receiver.accept(shortLived).value("valid").toBool());
        QTest::qWait(110);
        QVERIFY(!receiver.current().value("valid").toBool());
        QVERIFY(!receiver.current().contains("feeAtoms"));
        auto current = encode(payload(receiver.begin(expected)));
        QVERIFY(receiver.accept(current).value("valid").toBool());
        receiver.begin(expected);
        QVERIFY(!receiver.current().value("valid").toBool());
        const auto old = encode(payload(receiver.begin(expected)));
        receiver.begin(expected);
        QVERIFY(!receiver.accept(old).value("valid").toBool());
        receiver.begin(expected);
        QVERIFY(!receiver.accept(QByteArray(2049,' ')).value("valid").toBool());
        QVERIFY(receiver.begin(expected,0).isEmpty());
        QVERIFY(receiver.begin(expected,30001).isEmpty());
        auto cancelled = encode(payload(receiver.begin(expected)));
        receiver.cancel();
        QVERIFY(!receiver.accept(cancelled).value("valid").toBool());
        receiver.begin(expected);
        QVERIFY(!receiver.accept("{").value("valid").toBool());
    }
    void researchSnapshotCannotEnableTrading() {
        QTemporaryDir directory;
        DexEngine engine;
        const auto path = directory.filePath("offers.json");
        QVERIFY(!engine.readResearchMarket(path).value("valid").toBool());
        const auto now = QDateTime::currentSecsSinceEpoch();
        OfferIdentity maker;
        SignedOffer::Terms terms{"monzero-dex-offer-v1", "isolated-btc-xmz",
            "12345678-1234-4abc-8def-1234567890ab", "BTC/XMZ", "sell",
            "100000", "117250000000000000", now, now + 600};
        OfferBookStore book(path, terms.protocolId, terms.network);
        QVERIFY(book.insert(SignedOffer::create(terms, maker), now));
        const auto result = engine.readResearchMarket(path);
        QVERIFY(result.value("valid").toBool());
        QCOMPARE(result.value("offers").toList().size(), 1);
        QVERIFY(!result.value("executable").toBool());
        QVERIFY(!result.value("liquidityVerified").toBool());
        QVERIFY(!engine.signLocalOffer(terms.offerId));
        QVERIFY(!engine.publishOffer(terms.offerId));
        QVERIFY(engine.localOffers().isEmpty());
        QSignalSpy ready(&engine, &DexEngine::researchMarketReady);
        QVERIFY(engine.refreshResearchMarket(path));
        QVERIFY(engine.researchMarketBusy());
        QVERIFY(!engine.refreshResearchMarket(path));
        QCOMPARE(ready.size(), 0);
        QTRY_COMPARE(ready.size(), 1);
        QVERIFY(!engine.researchMarketBusy());
        const auto asyncResult = ready.at(0).at(0).toMap();
        QVERIFY(asyncResult.value("valid").toBool());
        QCOMPARE(asyncResult.value("offers").toList().size(), 1);
        QVERIFY(!asyncResult.value("executable").toBool());
        QVERIFY(engine.refreshResearchMarket(directory.filePath("missing.json")));
        QTRY_COMPARE(ready.size(), 2);
        QVERIFY(!ready.at(1).at(0).toMap().value("valid").toBool());
        QVERIFY(!engine.researchMarketBusy());
    }

    void destructionDuringSnapshotDoesNotLeaveEngineReferences() {
        QTemporaryDir directory;
        auto *engine = new DexEngine;
        QVERIFY(engine->refreshResearchMarket(directory.filePath("missing.json")));
        delete engine;
        QVERIFY(QThreadPool::globalInstance()->waitForDone(5000));
        QCoreApplication::processEvents();
    }

    void testAtomicBounds() {
        quint64 value = 0;
        QVERIFY(!DexUtils::parseAtomic("1", -1, value));
        QVERIFY(!DexUtils::parseAtomic("1", 20, value));
        QVERIFY(!DexUtils::parseAtomic("18446744073709551616", 8, value));
        QVERIFY(DexUtils::parseAtomic("0.00000001", 8, value));
        QCOMPARE(value, quint64(1));
        QVERIFY(DexUtils::parseAtomic("1", 11, value));
        QCOMPARE(value, quint64(100000000000ULL));
        QCOMPARE(DexUtils::formatAtomic(value, 11), QString("1"));
        QVERIFY(DexUtils::parseAtomic("0.00000000001", 11, value));
        QCOMPARE(value, quint64(1));
        QVERIFY(!DexUtils::parseAtomic("0.000000000001", 11, value));
    }
    void testOfferLimitAndDebit() {
        DexEngine engine;
        auto quote = engine.previewOrder("BTC / XMZ", "BUY", "0.001", "1172500", "unknown");
        QCOMPARE(quote.value("settlementXmz").toString(), QString("1172.5025"));
        QCOMPARE(quote.value("protocolFeeXmz").toString(), QString("0"));
        QVERIFY(!quote.value("executable").toBool());
        const auto sell = engine.previewOrder("BTC / XMZ", "SELL", "0.001", "1172500", "unknown");
        QCOMPARE(sell.value("settlementXmz").toString(), QString("1172.4975"));
        QCOMPARE(sell.value("protocolFeeXmz").toString(), QString("0"));
        for (int i = 0; i < 100; ++i)
            QVERIFY(engine.createLocalOffer("BTC / XMZ", "BUY", "1", "100", 3600).value("valid").toBool());
        QVERIFY(!engine.createLocalOffer("BTC / XMZ", "BUY", "1", "100", 3600).value("valid").toBool());
        QVERIFY(!engine.fundingPlan("BTC", "XMZ", "0", "1", "1", "100").value("executable").toBool());
    }
    void testPreviewFeeProvenance() {
        // Separate from executable quotes: previews must never imply measured fees.
        DexEngine previews;
        for (const auto &pair : previews.supportedPairs()) {
            for (const auto &side : {QString("BUY"), QString("SELL")}) {
                const auto offer = previews.createLocalOffer(pair, side, "1", "100", 3600);
                QVERIFY(offer.value("valid").toBool());
                QVERIFY(offer.contains("feeEstimateVerified"));
                QVERIFY(!offer.value("feeEstimateVerified").toBool());
                QCOMPARE(offer.value("feeEstimateSource").toString(), QString("fixed-research-placeholder"));
                QVERIFY(offer.value("settlementLabel").toString().startsWith("Estimated "));
                QVERIFY(!offer.value("executable").toBool());
            }
        }
        QCOMPARE(previews.localOffers().size(), previews.supportedPairs().size() * 2);
        for (const auto &entry : previews.localOffers()) {
            const auto saved = entry.toMap();
            QCOMPARE(saved.value("feeEstimateSource").toString(), QString("fixed-research-placeholder"));
            QVERIFY(saved.contains("feeEstimateVerified"));
            QVERIFY(!saved.value("feeEstimateVerified").toBool());
        }
    }
    void testFundingPlan() {
        DexEngine engine;
        auto plan = engine.fundingPlan("BTC", "XMZ", "0", "1", "1", "100");
        QVERIFY(plan.value("valid").toBool());
        QVERIFY(plan.value("funded").toBool());
        QVERIFY(!plan.value("balanceVerified").toBool());
        QVERIFY(!plan.value("executable").toBool());
        QCOMPARE(plan.value("netReceiveXmz").toString(), QString("98"));
        plan = engine.fundingPlan("BTC", "LTC", "1.99999999999", "1", "1", "0");
        QVERIFY(plan.value("valid").toBool());
        QVERIFY(!plan.value("funded").toBool());
        QCOMPARE(plan.value("shortfallXmz").toString(), QString("0.00000000001"));
        QVERIFY(engine.fundingPlan("BTC", "LTC", "2", "1", "1", "0").value("funded").toBool());
        plan = engine.fundingPlan("XMZ", "BTC", "102", "1", "1", "100");
        QVERIFY(plan.value("funded").toBool());
        QCOMPARE(plan.value("requiredUnlockedXmz").toString(), QString("102"));
        QVERIFY(!engine.fundingPlan("BTC", "XMZ", "0", "1", "1", "2.99999999999").value("valid").toBool());
        QVERIFY(!engine.fundingPlan("BTC", "LTC", "2", "1", "1", "1").value("valid").toBool());
        QVERIFY(!engine.fundingPlan("BTC", "BTC", "2", "1", "1", "0").value("valid").toBool());
        QVERIFY(!engine.fundingPlan("ETH", "XMZ", "2", "1", "1", "100").value("valid").toBool());
        QVERIFY(!engine.fundingPlan("BTC", "XMZ", "0", "0", "1", "100").value("valid").toBool());
        QVERIFY(!engine.fundingPlan("BTC", "XMZ", "-1", "1", "1", "100").value("valid").toBool());
        QVERIFY(!engine.fundingPlan("BTC", "XMZ", "0", "184467440.73709551615", "1", "100").value("valid").toBool());
        QVERIFY(!engine.fundingPlan("XMZ", "BTC", "0", "1", "1", "184467440.73709551615").value("valid").toBool());
    }
    void testValidation() {
        DexEngine engine;
        QVERIFY(engine.selfTest().value("passed").toBool());
        QVERIFY(!engine.createLocalOffer("BTC / XMZ", "BUY", "-1", "100", 3600).value("valid").toBool());
        QVERIFY(!engine.createLocalOffer("BTC / XMZ", "BUY", "1", "100", 0).value("valid").toBool());
        QVERIFY(!engine.activationReadiness("BTC / XMZ", {}).value("ready").toBool());
        const auto claimed = engine.activationReadiness("BTC / XMZ",
            {{"feeEnforcementVerified", true}, {"atomicSettlement", true}, {"ready", true}});
        QVERIFY(!claimed.value("ready").toBool());
        QVERIFY(claimed.contains("feeEnforcementVerified"));
        QVERIFY(!claimed.value("feeEnforcementVerified").toBool());
        QCOMPARE(claimed.value("checksRequired").toInt(), claimed.value("blockers").toStringList().size());
        QVERIFY(!engine.validateOffer({}));
        QVERIFY(!engine.signLocalOffer("missing"));
        QVERIFY(!engine.publishOffer("missing"));
        QVERIFY(!engine.matchOffers("a", "b"));
        QVERIFY(!engine.canTransition(OfferState::Draft, OfferState::Settled));
    }
    void testCancellation() {
        DexEngine engine;
        auto offer = engine.createLocalOffer("BTC / XMZ", "BUY", "1", "100", 3600);
        QCOMPARE(engine.localOffers().size(), 1);
        QVERIFY(engine.cancelLocalOffer(offer.value("id").toString()));
        QVERIFY(engine.localOffers().isEmpty());
        QVERIFY(!engine.cancelLocalOffer(offer.value("id").toString()));
    }
    void testOfferCreation() {
        DexEngine engine;
        auto result = engine.createLocalOffer("BTC / XMZ", "BUY", "1", "100", 3600);
        QVERIFY(result.value("valid").toBool());
    }
};

// Controlled transport fixture, not a native estimator or real wallet backend.
static int feeTransportHelper() {
    QFile input, output, errors;
    if (!input.open(stdin,QIODevice::ReadOnly) || !output.open(stdout,QIODevice::WriteOnly)
        || !errors.open(stderr,QIODevice::WriteOnly)) return 2;
    const auto bytes = input.read(2049);
    if (bytes.size() > 2048) return 2;
    auto object = QJsonDocument::fromJson(bytes).object();
    const auto mode = object.value("amountAtoms").toString();
    if (mode == "7") {
        const auto args = QCoreApplication::arguments();
        if (args.size() != 4 || args.at(2) != "--session-file" || object.size() != 8) return 2;
        QFile session(args.at(3));
        if (!session.open(QIODevice::ReadOnly) || session.readAll() != "controlled-session-marker") return 2;
        if (bytes.contains("session-file") || bytes.contains("controlled-session-marker")) return 2;
    }
    if (mode == "2") { output.write("{invalid"); return 0; }
    if (mode == "3") { output.write(QByteArray(2049,'x')); return 0; }
    if (mode == "4") { QThread::msleep(5000); return 0; }
    if (mode == "5") { errors.write(QByteArray(4097,'x')); return 0; }
    object["schema"] = "monzero-native-fee-preview-v1";
    object["source"] = "native-nonrelayed-construction";
    object["executable"] = false;
    object["feeAtoms"] = "250000000";
    object["weight"] = "2000";
    object["tipHash"] = QString(64,'2');
    object["tipHeight"] = "100";
    output.write(QJsonDocument(object).toJson(QJsonDocument::Compact));
    return mode == "6" ? 7 : 0;
}

// Optional coordinator-owned integration entry point. Public request data is
// read on stdin; this does not provision sessions or touch production wallets.
static int nativeFeeJobFixture(QCoreApplication &app) {
    const auto args = app.arguments();
    if (args.size() != 4) return 2;
    QFile input;
    if (!input.open(stdin,QIODevice::ReadOnly)) return 2;
    const auto bytes = input.read(2049);
    if (bytes.size() > 2048) return 2;
    const auto object = QJsonDocument::fromJson(bytes).object();
    if (object.size() != 8 || object.value("schema") != "monzero-native-fee-request-v1") return 2;
    NativeFeePreviewReceiver::Expected expected{object.value("wallet").toString(),
        object.value("destination").toString(),object.value("amountAtoms").toString(),
        object.value("account").toString(),object.value("priority").toString(),object.value("genesis").toString()};
    NativeFeePreviewController controller;
    NativeFeePreviewJob job(&controller);
    QObject::connect(&job,&NativeFeePreviewJob::completed,&app,[&](bool accepted) {
        if (!accepted) { app.exit(2); return; }
        QFile output;
        if (!output.open(stdout,QIODevice::WriteOnly)) { app.exit(2); return; }
        const auto response = QJsonDocument(QJsonObject::fromVariantMap(controller.preview())).toJson(QJsonDocument::Compact);
        if (output.write(response) != response.size() || !output.flush()) { app.exit(2); return; }
        app.exit(0);
    });
    if (!job.startWithSession(args.at(2),args.at(3),expected)) return 2;
    return app.exec();
}

// Funded fixture only: Python owns the offline daemon and performs setup RPCs
// before publishing the fee request. Qt owns the separate wallet RPC throughout.
static int ownedFeeJobFixture(QCoreApplication &app) {
    const auto args = app.arguments();
    const bool coordinated=args.value(1)=="--coordinated-fee-job-fixture";
    if (args.size()!=7 && !(coordinated && args.size()==8)) return 2;
    bool daemonOk=false, walletOk=false;
    const auto daemon=args.at(5).toUShort(&daemonOk), wallet=args.at(6).toUShort(&walletOk);
    if (!daemonOk || !walletOk) return 2;
    const QString genesis="84f9ebdac8924806f037482ec16fd59b271e954d3e00363dd6c7e4ce9dd659e4";
    const QDir root(args.at(4));
    SwapWalletRpcProcess owner;
    NativeFeePreviewController controller;
    NativeFeePreviewJob job(&controller);
    SwapWalletSession walletSession(&owner,args.at(2),genesis);
    if (args.size()==8 && !walletSession.pinHelperDigest(args.at(7))) return 2;
    QTimer poll;
    bool reported=false, requested=false;
    int phase=0;
    const QString fixtureWalletId=QUuid::createUuid().toString(QUuid::WithoutBraces);
    const QByteArray fixturePassword=QUuid::createUuid().toByteArray(QUuid::WithoutBraces);
    QString fixtureAddress;
    const auto writeJson = [&](const QString &name,const QJsonObject &object) {
        QSaveFile file(root.filePath(name));
        const auto bytes=QJsonDocument(object).toJson(QJsonDocument::Compact);
        return file.open(QIODevice::WriteOnly) && file.write(bytes)==bytes.size() && file.commit();
    };
    QObject::connect(&owner,&SwapWalletRpcProcess::stopped,&app,[&](bool clean) { app.exit(clean ? 0 : 2); });
    QObject::connect(&job,&NativeFeePreviewJob::completed,&app,[&](bool accepted) {
        if (!accepted || !writeJson("owned-fee-result.json",QJsonObject::fromVariantMap(controller.preview()))) owner.stop();
    });
    QObject::connect(&walletSession,&SwapWalletSession::operationCompleted,&app,[&](bool verified) {
        if (!verified) { owner.stop(); return; }
        bool written=false;
        if (phase==1 && walletSession.state()==SwapWalletSession::Open) {
            fixtureAddress=walletSession.address();
            written=writeJson("wallet-ready.json",{{"address",walletSession.address()},{"readyForTrading",false}});
        }
        if (phase==2 && walletSession.state()==SwapWalletSession::Open)
            written=writeJson("owned-fee-result.json",QJsonObject::fromVariantMap(walletSession.preview()));
        if (phase==3 && walletSession.state()==SwapWalletSession::Closed)
            written=writeJson("wallet-closed.json",{{"closed",true},{"readyForTrading",false}});
        if (phase==4 && walletSession.state()==SwapWalletSession::Open && walletSession.address()==fixtureAddress)
            written=writeJson("wallet-reopened.json",{{"address",walletSession.address()},{"readyForTrading",false}});
        if (phase==5 && walletSession.state()==SwapWalletSession::Closed)
            written=writeJson("wallet-closed-again.json",{{"closed",true},{"readyForTrading",false}});
        if (!written) owner.stop();
    });
    QObject::connect(&poll,&QTimer::timeout,&owner,[&] {
        if (QFileInfo::exists(root.filePath("service-stop"))) { owner.stop(); return; }
        if (!reported) {
            const auto session=owner.provisionHelperSession(genesis);
            if (session.isEmpty()) return;
            if (!writeJson("service-info.json",{{"directory",owner.dataDirectory()},
                {"login",owner.loginFile()},{"helperSession",session}})) { owner.stop(); return; }
            reported=true;
        }
        if (coordinated && phase==0 && QFileInfo::exists(root.filePath("wallet-create"))) {
            phase=1;
            if (!walletSession.create(fixtureWalletId,fixturePassword)) owner.stop();
            return;
        }
        if (coordinated && phase==2 && QFileInfo::exists(root.filePath("wallet-close"))) {
            phase=3;
            if (!walletSession.close()) owner.stop();
            return;
        }
        if (coordinated && phase==3 && QFileInfo::exists(root.filePath("wallet-reopen"))) {
            phase=4;
            if (!walletSession.open(fixtureWalletId,fixturePassword,fixtureAddress)) owner.stop();
            return;
        }
        if (coordinated && phase==4 && QFileInfo::exists(root.filePath("wallet-close-again"))) {
            phase=5;
            if (!walletSession.close()) owner.stop();
            return;
        }
        const QFileInfo info(root.filePath("owned-fee-request.json"));
        if (requested || !info.exists()) return;
        requested=true;
        QFile request(info.filePath());
        if (!info.isFile() || info.isSymLink() || info.size()>2048 || !request.open(QIODevice::ReadOnly)) { owner.stop(); return; }
        const auto object=QJsonDocument::fromJson(request.read(2049)).object();
        if (object.size()!=8 || object.value("schema")!="monzero-native-fee-request-v1" || object.value("genesis")!=genesis) { owner.stop(); return; }
        NativeFeePreviewReceiver::Expected expected{object.value("wallet").toString(),
            object.value("destination").toString(),object.value("amountAtoms").toString(),
            object.value("account").toString(),object.value("priority").toString(),genesis};
        if (coordinated) {
            if (phase!=1 || expected.wallet!=walletSession.address()) { owner.stop(); return; }
            phase=2;
            if (!walletSession.estimateFee(expected.destination,expected.amountAtoms,expected.account,expected.priority)) owner.stop();
        } else if (!job.startWithOwner(args.at(2),&owner,expected)) owner.stop();
    });
    if (!owner.startFresh(args.at(3),root.absolutePath(),daemon,wallet)) return 2;
    poll.start(50);
    QTimer::singleShot(180000,&owner,&SwapWalletRpcProcess::stop);
    return app.exec();
}

int main(int argc,char **argv) {
    QCoreApplication app(argc,argv);
    if(app.arguments().value(1)=="--bch-light-engine-probe") {auto args=app.arguments();args.removeAt(1);return bchLightEngineProbe(args);}
    if (app.arguments().size()==5 && app.arguments()[1]=="--light-wallet-folders-fixture") {
        QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,app.arguments()[2]);
        DexEngine engine;if(!engine.configureLightWalletSetup(app.arguments()[3],app.arguments()[4]))return 2;
        QFile output;if(!output.open(stdout,QIODevice::WriteOnly))return 3;
        output.write(QJsonDocument::fromVariant(engine.lightWallets()).toJson(QJsonDocument::Compact));return 0;
    }
    if (app.arguments().value(1)=="--owned-fee-job-fixture"
        || app.arguments().value(1)=="--coordinated-fee-job-fixture") return ownedFeeJobFixture(app);
    if (app.arguments().value(1) == "--swap-wallet-process-fixture"
        || app.arguments().value(1) == "--swap-wallet-resume-fixture") {
        const auto args = app.arguments();
        const bool resume = args.value(1) == "--swap-wallet-resume-fixture";
        if (resume ? args.size()!=7 : (args.size()!=6 && args.size()!=7)) return 2;
        const QString controlHelper = !resume && args.size()==7 ? args.at(6) : QString();
        bool daemonOk = false, walletOk = false;
        const auto daemon = args.at(4).toUShort(&daemonOk), wallet = args.at(5).toUShort(&walletOk);
        if (!daemonOk || !walletOk) return 2;
        SwapWalletRpcProcess service;
        QTimer stopPoll;
        bool reported = false;
        bool controlStarted = false;
        int controlStep = 0;
        QString controlAddress;
        const QString controlId = QUuid::createUuid().toString(QUuid::WithoutBraces);
        // Disposable fixture secret only; never supplied in arguments or metadata.
        const QByteArray controlPassword = QUuid::createUuid().toByteArray(QUuid::WithoutBraces);
        std::function<void()> nextControl;
        nextControl = [&] {
            if (controlStep==4) {
                QSaveFile done(QDir(args.at(3)).filePath("service-control-result.json"));
                const auto bytes = QJsonDocument(QJsonObject{{"schema","qt-wallet-control-fixture-v1"},
                    {"completed",4},{"address",controlAddress},{"readyForTrading",false}}).toJson(QJsonDocument::Compact);
                if (!done.open(QIODevice::WriteOnly) || done.write(bytes)!=bytes.size() || !done.commit()) service.stop();
                return;
            }
            const QString operation = QStringList{"create","close","open","close"}.at(controlStep);
            auto *job = new NativeWalletControlJob(&service,&service);
            QObject::connect(job,&NativeWalletControlJob::completed,&service,[&,job](bool verified) {
                if (!verified) { job->deleteLater(); service.stop(); return; }
                const auto result = job->result();
                if (controlStep==0) controlAddress = result.value("address").toString();
                if (result.value("address").toString()!=controlAddress || result.value("readyForTrading").toBool()) {
                    job->deleteLater(); service.stop(); return;
                }
                ++controlStep;
                job->deleteLater();
                QTimer::singleShot(0,&service,nextControl);
            });
            if (!job->start(controlHelper,service.provisionHelperSession(QString(64,'1')),operation,
                operation=="close" ? QString() : controlId,
                operation=="close" ? QByteArray() : controlPassword,
                controlStep==0 ? QString() : controlAddress)) {
                job->deleteLater(); service.stop();
            }
        };
        const auto report = [&] {
            if (reported) return;
            const auto session = service.provisionHelperSession(QString(64,QLatin1Char('1')));
            if (session.isEmpty()) return; // The child may not have written its login yet.
            QSaveFile info(QDir(args.at(3)).filePath("service-info.json"));
            const auto bytes = QJsonDocument(QJsonObject{{"directory",service.dataDirectory()},
                {"login",service.loginFile()},{"helperSession",session}}).toJson(QJsonDocument::Compact);
            if (!info.open(QIODevice::WriteOnly) || info.write(bytes) != bytes.size() || !info.commit()) {
                service.stop();
                app.exit(2);
            }
            reported = true;
        };
        QObject::connect(&service,&SwapWalletRpcProcess::processStarted,&app,report);
        QObject::connect(&service,&SwapWalletRpcProcess::stopped,&app,[&](bool clean) { app.exit(clean ? 0 : 2); });
        QObject::connect(&stopPoll,&QTimer::timeout,&service,[&] {
            if (QFileInfo::exists(QDir(args.at(3)).filePath("service-stop"))) service.stop();
            else report();
            if (reported && !controlStarted && !controlHelper.isEmpty()
                && QFileInfo::exists(QDir(args.at(3)).filePath("service-control-start"))) {
                controlStarted = true;
                nextControl();
            }
        });
        QTimer::singleShot(90000,&service,&SwapWalletRpcProcess::stop);
        stopPoll.start(100);
        if (resume ? !service.resumeClean(args.at(2),args.at(6),daemon,wallet)
            : !service.startFresh(args.at(2),args.at(3),daemon,wallet)) return 2;
        return app.exec();
    }
    if (app.arguments().value(1) == "--wallet-dir") {
        const auto args = app.arguments();
        if (args.size() != 14 || args.at(3) != "--daemon-address" || args.at(4) != "127.0.0.1:1"
            || args.at(5) != "--rpc-bind-ip" || args.at(6) != "127.0.0.1"
            || args.at(7) != "--rpc-bind-port" || !QStringList{"2","3","4","6"}.contains(args.at(8)) || args.at(9) != "--non-interactive"
            || args.at(10) != "--max-concurrency" || args.at(11) != "2" || args.at(12) != "--log-file"
            || args.at(2) != QDir::current().filePath("wallets")) return 2;
        QFile marker(QDir(args.at(2)).filePath("retained-marker"));
        const QString loginPath = QDir::current().filePath("monzero-wallet-rpc." + args.at(8) + ".login");
        if (args.at(8) == "4") {
            // Simulate a cleanup failure without changing filesystem-wide permissions.
            if (!QDir().mkdir(loginPath)) return 2;
            QFile retained(QDir(loginPath).filePath("retained"));
            if (!retained.open(QIODevice::WriteOnly) || !marker.open(QIODevice::WriteOnly)) return 2;
            retained.write("fixture");
            marker.write("disposable-wallet-marker");
            return 0;
        }
        QFile login(loginPath);
        if (!marker.open(QIODevice::WriteOnly) || !login.open(QIODevice::WriteOnly)) return 2;
        if (!login.setPermissions(QFile::ReadOwner)) return 2;
        if (marker.write("disposable-wallet-marker") < 0 || login.write("fixture:fixture") < 0) return 2;
        if (args.at(8) == "6") { marker.close(); login.close(); QTimer::singleShot(1500,&app,&QCoreApplication::quit); return app.exec(); }
        return args.at(8) == "3" ? 7 : 0;
    }
    if (app.arguments().value(1) == "--recovery-stdio-v1") {
        QFile input, output;
        if (!input.open(stdin,QIODevice::ReadOnly) || !output.open(stdout,QIODevice::WriteOnly)) return 2;
        const auto request=QJsonDocument::fromJson(input.read(2049)).object();
        if (request.value("minimumConfirmations")=="11") { QThread::msleep(5000); return 0; }
        QJsonObject reply{{"schema","monzero-native-recovery-v1"},{"requestId",request.value("requestId")},
            {"source","local-wallet-reconciliation"},{"status","confirmed"},{"retryAllowed",false},
            {"executable",false},{"confirmations","20"}};
        for (const auto field : {"genesis","wallet","lockTxid","txid"}) reply[field]=request.value(field);
        if (request.value("minimumConfirmations")=="13") reply["requestId"]="wrong-id";
        output.write(QJsonDocument(reply).toJson(QJsonDocument::Compact));
        return 0;
    }
    if (app.arguments().value(1) == "--wallet-control-stdio-v1") {
        QFile input, output;
        if (!input.open(stdin,QIODevice::ReadOnly) || !output.open(stdout,QIODevice::WriteOnly)) return 2;
        const auto request = QJsonDocument::fromJson(input.read(4097)).object();
        const auto mode = request.value("password").toString();
        if (mode == "timeout") { QThread::msleep(5000); return 0; }
        QJsonObject reply{{"schema","monzero-wallet-control-result-v1"},{"requestId",request.value("requestId")},
            {"operation",request.value("operation")},{"readyForTrading",false},
            {"address","FSf9UZS3uZwJ8QgRfFWTzmJ8QgRfFWTzmJ8QgRfFWTzmJ7suhUXwdrDJ8QgRfFWTzmJ8QgRfFWTzmJ8QgRfFWTzmCYGLw3H"}};
        if (mode == "wrong-id") reply["requestId"] = "obsolete";
        if (mode == "extra") reply["unexpected"] = true;
        output.write(QJsonDocument(reply).toJson(QJsonDocument::Compact));
        return 0;
    }
    if (app.arguments().value(1) == "--native-fee-job-fixture") return nativeFeeJobFixture(app);
    if (app.arguments().contains("--fee-preview-stdio-v1")) return feeTransportHelper();
    DexEngineTest test;
    return QTest::qExec(&test,argc,argv);
}
#include "test_dex.moc"
