#ifndef MONZERO_DEX_ENGINE_H
#define MONZERO_DEX_ENGINE_H

#include <QObject>
#include <QVariantMap>
#include <QJsonObject>
#include <QVariantList>
#include <QStringList>
#include <functional>
#include <QFutureWatcher>
#include <QPointer>
#include <QHash>
#include <QJsonArray>
#include <QSet>
#include "DexWalletKeyRing.h"
class DexExchangeFeed;

enum class OfferState { Draft, Quoted, Matched, XmzLocked, ExternalLocked, Redeemable, Settled, Refunding, Refunded, Expired, Cancelled };
class NativeFeePreviewController;
class SwapWalletSession;
class SwapWalletRpcProcess;
class QTimer;
class DexRiskControl;
class NativeQuoteCoordinator;
class BchAdmissionJob;
class BchFundingReceiptJob;
class BchNativePreparationJob;
class BchNativeRelayJob;
class BchNativeProofJob;
class BchNativeObservationJob;
class EvmTradeJob;
class EvmMarketJob;
class DirectMarketJob;
class BtcMarketJob;
class DexWalletService;
class BchSuccessReleaseReviewJob;
class BchSuccessPreparationJob;
class BchPublicationRepairJob;
class BchRefundProtectionJob;
class BchRecoveryRetentionJob;
class BchCancellationJob;
class BchPunishmentJob;
class BchRefundWalletJob;
class BchRefundReleaseJob;
class BchFundingJob;
class BchPreparationJob;
class LitecoinLightJob;
class LitecoinLightFundingController;
class BchLightFundingController;
class LitecoinJournalJob;
class LitecoinNegotiationSession;
class LitecoinReservationJob;
class LitecoinRedemptionJob;
class LitecoinPeerStartup;

class DexEngine : public QObject {
    Q_OBJECT
    Q_PROPERTY(QVariantMap litecoinLightFundingStatus READ litecoinLightFundingStatus NOTIFY litecoinStateChanged)
    Q_PROPERTY(QVariantMap lightWallets READ lightWallets NOTIFY lightWalletsChanged)
    // Ticker and name of the swap chain selected at startup ("LTC"/"Litecoin" or "BTC"/"Bitcoin").
    Q_PROPERTY(QString swapCoin READ swapCoin CONSTANT)
    Q_PROPERTY(QString swapCoinName READ swapCoinName CONSTANT)
    Q_PROPERTY(QVariantMap litecoinLightStatus READ litecoinLightStatus NOTIFY litecoinLightChanged)
    Q_PROPERTY(QVariantMap bchPreparationStatus READ bchPreparationStatus NOTIFY bchPreparationChanged)
    Q_PROPERTY(QVariantMap bchFundingStatus READ bchFundingStatus NOTIFY bchFundingChanged)
    Q_PROPERTY(QVariantMap bchFundingReceiptStatus READ bchFundingReceiptStatus NOTIFY bchFundingReceiptChanged)
    Q_PROPERTY(QVariantMap bchNativePreparationStatus READ bchNativePreparationStatus NOTIFY bchNativePreparationChanged)
    Q_PROPERTY(QVariantMap bchNativeRelayStatus READ bchNativeRelayStatus NOTIFY bchNativeRelayChanged)
    Q_PROPERTY(QVariantMap bchNativeProofStatus READ bchNativeProofStatus NOTIFY bchNativeProofChanged)
    Q_PROPERTY(QVariantMap bchNativeObservationStatus READ bchNativeObservationStatus NOTIFY bchNativeObservationChanged)
    Q_PROPERTY(QVariantMap evmTradeStatus READ evmTradeStatus NOTIFY evmTradeChanged)
    Q_PROPERTY(QVariantList evmTrades READ evmTrades NOTIFY evmTradeChanged)
    Q_PROPERTY(QVariantMap evmMarketStatus READ evmMarketStatus NOTIFY evmMarketChanged)
    Q_PROPERTY(QVariantMap xmrMarketStatus READ xmrMarketStatus NOTIFY evmMarketChanged)
    Q_PROPERTY(QVariantMap directMarketStatus READ directMarketStatus NOTIFY directMarketChanged)
    Q_PROPERTY(QVariantMap btcMarketStatus READ btcMarketStatus NOTIFY btcMarketChanged)
    Q_PROPERTY(QVariantMap dexWalletStatus READ dexWalletStatus NOTIFY dexWalletChanged)
    Q_PROPERTY(QVariantMap xmrWalletStatus READ xmrWalletStatus NOTIFY xmrWalletChanged)
    // Read-only public data for the in-app exchange (Linux): candles, trades, balance, USD prices
    Q_PROPERTY(QObject *exchangeFeed READ exchangeFeed CONSTANT)
    Q_PROPERTY(QVariantMap bchSuccessReleaseReviewStatus READ bchSuccessReleaseReviewStatus NOTIFY bchSuccessReleaseReviewChanged)
    Q_PROPERTY(QVariantMap bchPublicationRepairStatus READ bchPublicationRepairStatus NOTIFY bchPublicationRepairChanged)
    Q_PROPERTY(QVariantMap bchSuccessPreparationStatus READ bchSuccessPreparationStatus NOTIFY bchSuccessPreparationChanged)
    Q_PROPERTY(QVariantMap bchSuccessSignedReleaseReviewStatus READ bchSuccessSignedReleaseReviewStatus NOTIFY bchSuccessSignedReleaseReviewChanged)
    Q_PROPERTY(QVariantMap bchSuccessSignatureReviewStatus READ bchSuccessSignatureReviewStatus NOTIFY bchSuccessSignatureReviewChanged)
    Q_PROPERTY(QVariantMap bchRefundProtectionStatus READ bchRefundProtectionStatus NOTIFY bchRefundProtectionChanged)
    Q_PROPERTY(QVariantMap bchRecoveryRetentionStatus READ bchRecoveryRetentionStatus NOTIFY bchRecoveryRetentionChanged)
    Q_PROPERTY(QVariantMap bchRefundWalletStatus READ bchRefundWalletStatus NOTIFY bchRefundWalletChanged)
    Q_PROPERTY(QVariantMap dexRiskStatus READ dexRiskStatus NOTIFY dexRiskChanged)
    Q_PROPERTY(QVariantList tradeFolders READ tradeFolders NOTIFY tradeFoldersChanged)
    Q_PROPERTY(QString loadedTradeId READ loadedTradeId NOTIFY tradeFoldersChanged)
    Q_PROPERTY(QString litecoinStartRefusal READ litecoinStartRefusal NOTIFY dexRiskChanged)
    Q_PROPERTY(QVariantMap bchPunishmentStatus READ bchPunishmentStatus NOTIFY bchPunishmentChanged)
    Q_PROPERTY(QVariantMap bchCancellationStatus READ bchCancellationStatus NOTIFY bchCancellationChanged)
    Q_PROPERTY(QVariantMap bchRefundReleaseStatus READ bchRefundReleaseStatus NOTIFY bchRefundReleaseChanged)
    Q_PROPERTY(QVariantMap bchLightFundingStatus READ bchLightFundingStatus NOTIFY bchLightFundingChanged)
    Q_PROPERTY(QVariantMap bchAdmissionStatus READ bchAdmissionStatus NOTIFY bchAdmissionChanged)
    Q_PROPERTY(QVariantMap litecoinAppStatus READ litecoinAppStatus NOTIFY litecoinStateChanged)
    Q_PROPERTY(QVariantMap litecoinFundingStatus READ litecoinFundingStatus NOTIFY litecoinStateChanged)
    Q_PROPERTY(QVariantMap litecoinPaymentStatus READ litecoinPaymentStatus NOTIFY litecoinStateChanged)
    Q_PROPERTY(QVariantMap litecoinRedemptionStatus READ litecoinRedemptionStatus NOTIFY litecoinStateChanged)
    Q_PROPERTY(QVariantMap litecoinReservationStatus READ litecoinReservationStatus NOTIFY litecoinStateChanged)
    Q_PROPERTY(QVariantMap litecoinNegotiationStatus READ litecoinNegotiationStatus NOTIFY litecoinStateChanged)
    Q_PROPERTY(QVariantMap litecoinJournalStatus READ litecoinJournalStatus NOTIFY litecoinStateChanged)
    Q_PROPERTY(bool researchMarketBusy READ researchMarketBusy NOTIFY researchMarketBusyChanged)
    Q_PROPERTY(QVariantMap nativeFeePreview READ nativeFeePreview NOTIFY nativeFeePreviewChanged)
    Q_PROPERTY(QVariantMap nativeWalletStatus READ nativeWalletStatus NOTIFY nativeWalletStatusChanged)
    Q_PROPERTY(QVariantMap nativeRecoveryStatus READ nativeRecoveryStatus NOTIFY nativeRecoveryStatusChanged)
    Q_PROPERTY(QVariantMap nativeQuoteReview READ nativeQuoteReview NOTIFY nativeQuoteReviewChanged)
    Q_PROPERTY(QVariantMap nativeQuoteStatus READ nativeQuoteStatus NOTIFY nativeQuoteReviewChanged)
public:
    explicit DexEngine(QObject *parent = nullptr);
    ~DexEngine();
    bool configureLightWallet(const QString &coin,const QString &path);
    bool configureLightWalletSetup(const QString &helper,const QString &digest);
    Q_PROPERTY(bool lightWalletSetupAvailable READ lightWalletSetupAvailable NOTIFY lightWalletsChanged)
    bool lightWalletSetupAvailable() const {return !m_lightSetupHelper.isEmpty();}
    Q_PROPERTY(QVariantMap lightWalletSetupNotices READ lightWalletSetupNotices NOTIFY lightWalletsChanged)
    QVariantMap lightWalletSetupNotices() const {return m_lightSetupNotices;}
    Q_INVOKABLE QVariantMap reviewLightWalletHelperUpgrade(const QString &coin,const QString &directory) const;
    Q_INVOKABLE bool upgradeLightWalletHelper(const QString &coin,const QString &directory,const QString &commitment);
    Q_INVOKABLE bool openLocalLightWallet(const QString &coin,const QString &directory);
    Q_INVOKABLE bool prepareLocalBackupRestore(const QString &coin,const QString &network,const QString &directory,const QString &backup,const QString &host,int port);
    Q_INVOKABLE bool previewLightBackupImport(const QString &coin,const QString &password);
    Q_INVOKABLE bool importLightBackup(const QString &coin,const QString &digest,const QString &password,bool approved);
    Q_INVOKABLE bool prepareLocalLightWallet(const QString &coin,const QString &network,const QString &directory,const QString &host,int port,int accountIndex=0);
    QVariantMap lightWallets() const;
    QString swapCoin() const;
    QString swapCoinName() const;
    Q_INVOKABLE bool prepareLightPayment(const QString &coin,const QVariantMap &payment);
    Q_INVOKABLE bool reopenLightPayment(const QString &coin,const QString &requestId,const QVariantMap &payment,const QVariantMap &review);
    Q_INVOKABLE bool signLightPayment(const QString &coin,const QString &commitment,const QString &password);
    Q_INVOKABLE bool checkLightPaymentSend(const QString &coin,const QString &requestId,const QVariantMap &payment,const QVariantMap &review);
    Q_INVOKABLE bool sendLightPayment(const QString &coin,const QString &commitment,const QString &txid,const QVariantMap &endpoint);
    Q_INVOKABLE bool reconcileLightPayment(const QString &coin,const QString &requestId,const QVariantMap &payment,const QVariantMap &review);
    Q_INVOKABLE bool loadLightPaymentRequests(const QString &coin);
    Q_INVOKABLE bool activateLightWalletImport(const QString &coin,const QString &digest,const QString &password,bool approved);
    Q_INVOKABLE bool recoverLightWalletImport(const QString &coin,const QString &digest,const QString &password,bool approved);
    Q_INVOKABLE bool discoverLightWalletImport(const QString &coin,int receiveMinimum,int changeMinimum,bool approved);
    Q_INVOKABLE bool previewLightWalletImport(const QString &coin,const QString &digest,const QString &phrase,const QString &passphrase);
    Q_INVOKABLE bool importLightWalletMnemonic(const QString &coin,const QString &digest,const QString &phrase,const QString &passphrase,const QString &password,const QString &confirmation,bool approved);
    Q_INVOKABLE bool restoreLightWalletMnemonic(const QString &coin,const QString &digest,const QString &phrase,const QString &passphrase,const QString &password,const QString &confirmation,bool approved);
    Q_INVOKABLE bool restoreLightWalletRecovery(const QString &coin,const QString &digest,const QString &seed,const QString &password,const QString &confirmation,bool approved);
    Q_INVOKABLE bool revealLightWalletRecovery(const QString &coin,const QString &digest,const QString &password,bool approved);
    Q_INVOKABLE QString lightWalletRecoveryPassphrase(const QString &coin) const;
    Q_INVOKABLE QString lightWalletRecoverySeed(const QString &coin) const;
    Q_INVOKABLE void hideLightWalletRecovery(const QString &coin);
    Q_INVOKABLE bool createLightWallet(const QString &coin,const QString &digest,const QString &password,const QString &confirmation);
    Q_INVOKABLE bool reviewCreatedLightWallet(const QString &coin);
    Q_INVOKABLE bool openCreatedLightWallet(const QString &coin,const QString &digest);
    Q_INVOKABLE bool receiveLightWallet(const QString &coin);
    Q_INVOKABLE bool backupLightWallet(const QString &coin,const QString &directory,const QString &password,bool save);
    Q_INVOKABLE bool restoreLightWallet(const QString &coin,const QString &directory,const QString &digest,const QString &password);
    Q_INVOKABLE bool synchronizeLightWallet(const QString &coin,quint32 maximumHeaders);
    Q_INVOKABLE bool refreshLightWallet(const QString &coin);
    Q_INVOKABLE void cancelLightWallet(const QString &coin);
    bool configureLitecoinLight(const QString &path);
    QVariantMap litecoinLightStatus() const;
    Q_INVOKABLE bool requestLitecoinLightStatus();
    Q_INVOKABLE bool synchronizeLitecoinLight(quint32 maximumDownloadHeaders);
    Q_INVOKABLE bool prepareLitecoinLightPayment(const QString &requestId,const QVariantMap &payment,quint32 gap,quint32 addresses,quint32 entries);
    Q_INVOKABLE bool recoverSignedLitecoinPayment(const QString &requestId,const QVariantMap &payment,const QVariantMap &savedReview);
    Q_INVOKABLE bool signReviewedLitecoinPayment(const QString &commitment,const QString &password);
    Q_INVOKABLE bool checkLitecoinPaymentSendStatus(const QString &requestId,const QVariantMap &payment,const QVariantMap &savedReview,quint32 gap,quint32 addresses,quint32 entries);
    Q_INVOKABLE bool sendReviewedLitecoinPayment(const QString &commitment,const QString &txid,const QVariantMap &endpoint);
    Q_INVOKABLE bool createLitecoinWallet(const QString &digest,const QString &password,const QString &confirmation);
    Q_INVOKABLE bool reviewCreatedLitecoinWallet();
    Q_INVOKABLE bool openCreatedLitecoinWallet(const QString &digest);
    Q_INVOKABLE bool restoreLitecoinWallet(const QString &directory,const QString &digest,const QString &password);
    Q_INVOKABLE bool backupLitecoinWallet(const QString &directory,const QString &password,bool save);
    Q_INVOKABLE bool reconcileLitecoinPayment(const QString &requestId,const QVariantMap &payment,const QVariantMap &savedReview,quint32 maximumHeaders,quint32 maximumHistory);
    Q_INVOKABLE bool reopenLitecoinPayment(const QString &requestId,const QVariantMap &payment,const QVariantMap &review,quint32 gap,quint32 addresses,quint32 entries);
    Q_INVOKABLE bool estimateLitecoinPaymentFee(const QVariantMap &quote,quint32 gap,quint32 addresses,quint32 entries);
    Q_INVOKABLE bool prepareCurrentLitecoinPayment(const QVariantMap &payment,quint32 gap,quint32 addresses,quint32 entries);
    Q_INVOKABLE bool loadLitecoinPaymentRequests();
    Q_INVOKABLE bool initializeLitecoinLightWallet();
    Q_INVOKABLE bool receiveLitecoinLightWallet(const QString &requestId);
    Q_INVOKABLE bool showLitecoinReceivingAddress();
    Q_INVOKABLE bool refreshLitecoinLightWallet(quint32 gap,quint32 addresses,quint32 entries);
    Q_INVOKABLE void cancelLitecoinLight();
    void requestBchStartupChecks();
    bool configureBchPreparation(const QString &path);
    bool configureBchSigningRecovery(const QString &path);
    Q_INVOKABLE bool requestBchSigningRecoveryReview();
    Q_INVOKABLE bool importBchSigningRecovery(const QString &commitment);
    QVariantMap bchPreparationStatus() const;
    Q_INVOKABLE bool prepareBchFunding();
    Q_INVOKABLE bool requestBchPreparationCheck();
    Q_INVOKABLE bool requestBchSigningReview();
    Q_INVOKABLE bool requestBchSigningCheck();
    Q_INVOKABLE bool submitBchSigning(const QString &commitment);
    Q_INVOKABLE bool requestBchLockReview();
    Q_INVOKABLE bool requestBchLockCheck();
    Q_INVOKABLE bool submitBchLock(const QString &commitment);
    bool configureBchFunding(const QString &path);
    bool configureBchFundingSubmission(const QString &path);
    QVariantMap bchFundingStatus() const;
    Q_INVOKABLE bool requestBchFundingReview();
    Q_INVOKABLE bool requestBchFundingCheck();
    Q_INVOKABLE bool requestBchFundingObservation();
    Q_INVOKABLE bool submitBchFunding(const QString &commitment);
    bool configureBchFundingReceipt(const QString &path);
    bool configureBchNativePreparation(const QString &path);
    bool configureBchNativeRelay(const QString &path);
    bool configureBchNativeProof(const QString &path,const QJsonObject &fundingContext={});
    bool configureBchRefundProtection(const QString &path);
    bool configureBchRecoveryRetention(const QString &path);
    bool configureBchRefundWallet(const QString &path);
    bool configureBchRefundWalletReview(const QString &path);
    // Native coordinator only; no QML attachment of arbitrary RPC services.
    bool attachBchRefundWalletService(SwapWalletRpcProcess *owner);
    bool provisionBchRefundWalletService(SwapWalletRpcProcess *owner,const QString &bchRpcFile,const QString &observerRpcFile);
    // Startup coordinator: binds one trade-bound service directory, resumes it only
    // when cleanly stopped, then provisions/attaches the review. Never creates a
    // replacement service or retries a refused/recovery-required directory.
    bool configureBchRefundWalletService(const QString &path);
    // Blocking clean stop for application shutdown (bounded by the service's own kill timer).
    void shutdownBchRefundWalletService();
    // At quit: the XMZ and Monero trading-wallet services (and running trades' swap wallets) ended
    void shutdownWalletServices();
    bool submitBchRefundWallet(const QString &commitment,QByteArray &&password);
    Q_INVOKABLE bool approveBchRefundWallet(const QString &commitment,const QString &password,const QString &confirmation,bool approved);
    Q_INVOKABLE bool requestBchRefundWalletReview(const QString &action);
    QVariantMap bchRefundWalletStatus() const;
    Q_INVOKABLE bool requestBchRefundWalletCheck();
    bool configureBchPunishment(const QString &path);
    bool configureBchPunishmentObservation(const QString &path);
    bool configureBchPunishmentSubmission(const QString &path);
    Q_INVOKABLE bool submitBchPunishment(const QString &commitment);
    Q_INVOKABLE bool observeBchPunishment();
    QVariantMap bchPunishmentStatus() const;
    Q_INVOKABLE bool requestBchPunishmentReview();
    Q_INVOKABLE bool requestBchPunishmentCheck();
    bool configureBchCancellation(const QString &path);
    bool configureBchRefundRelease(const QString &path);
    bool configureBchCancellationSubmission(const QString &path);
    bool configureBchRefundReleaseSubmission(const QString &path);
    Q_INVOKABLE bool observeBchCancellation();
    Q_INVOKABLE bool observeBchRefundRelease();
    QVariantMap bchFundingReceiptStatus() const;
    QVariantMap bchNativePreparationStatus() const;
    QVariantMap bchNativeRelayStatus() const;
    QVariantMap bchNativeProofStatus() const;
    bool configureBchNativeObservation(const QString &path);
    QVariantMap bchNativeObservationStatus() const;
    // XMZ<->BNB/ETH trade (prototype): pinned helper config, plus a private file holding the
    // wallet seed until the vault supplies it. Steps run every 20 s while the trade is open,
    // so protective steps never wait for a click; locking needs the user's approval.
    bool configureEvmTrade(const QString &config,const QString &seedFile);
    QVariantMap evmTradeStatus() const;
    Q_INVOKABLE bool refreshEvmTrade();
    Q_INVOKABLE bool approveEvmTrade(const QString &commitment);
    // After the trade: pay what its account holds to the user's own wallet (e.g. MetaMask)
    Q_INVOKABLE bool payoutEvmTrade(const QString &address);
    // Give up the agreed trade before approving it (nothing is locked yet); the wallet is then free
    // for another trade. The other side gets its coin back after its time limit if it already locked.
    Q_INVOKABLE bool abandonEvmTrade();
    // Several trades run side by side (each its own folder, swap wallet and helper run; the helper
    // runs for one trade at a time, so their transactions never race). evmTradeStatus is the one on
    // the trade card; evmTrades lists them all (short form) and selectEvmTrade puts one on the card.
    QVariantList evmTrades() const;
    Q_INVOKABLE bool selectEvmTrade(const QString &tradeDir);
    // Approve every trade that is waiting for it (each through the kill switch and caps); the count started
    Q_INVOKABLE int approveAllEvmTrades();
    // Approve each trade as soon as its terms are agreed (the user's choice, on by default)
    Q_INVOKABLE void setAutoApproveEvmTrades(bool on);
    // The user's own wallets per coin ({"SOL": address, ...}) as saved in the Exchange: finished
    // trades are paid out there by themselves (before the DEX page's connected account)
    Q_PROPERTY(QVariantMap ownWallets READ ownWallets NOTIFY evmMarketChanged)
    Q_INVOKABLE void setOwnWallets(const QVariantMap &byCoin) {m_ownWallets=byCoin;emit evmMarketChanged();}
    QVariantMap ownWallets() const {return m_ownWallets;}
    // Public offers for XMZ<->ETH/BNB through the open relays (see EvmMarketJob). Uses the same
    // seed file as the trade. A taken offer becomes the EVM trade above.
    bool configureEvmMarket(const QString &config,const QString &seedFile);
    // One market per chain (ETH, BNB); from a config the app wrote or a prototype file
    bool addEvmMarket(const QString &config);
    // Writes and starts the ETH/BNB markets of this stage on the app's own wallets (no hand-made configs)
    void setUpEvmMarkets();
    static QStringList defaultRelays();
    // Writes and starts the BTC/LTC market of this stage (trade kit layout) on the app's wallets and
    // the user's light wallet; waits until both are ready and the light wallet gave an address
    void setUpUtxoMarket();
    bool m_utxoAuto=false,m_utxoAsked=false;
    QString m_journalHelper;
    // The bundled journal helper the BTC/LTC market uses (set at startup, before the wallets start)
    void setJournalHelper(const QString &path) {m_journalHelper=path;}
    QString m_xmzGenesis,m_utxoMessage;
    bool m_evmAuto=false;
    QVariantMap evmMarketStatus() const;
    Q_INVOKABLE bool refreshEvmOffers(const QString &pair);
    // side: "sell-xmz" (we sell XMZ for the coin) or "buy-xmz"; amounts as decimal text in coins
    // minXmzAmount: empty for a whole offer, else the least XMZ one take may be (a partial offer)
    Q_INVOKABLE bool postEvmOffer(int chainId,const QString &side,const QString &coinAmount,const QString &xmzAmount,int lifetimeHours,const QString &minXmzAmount=QString(),bool renew=false);
    // Keep an open offer of ours open (posted again shortly before it expires, while the wallet runs)
    Q_INVOKABLE bool setEvmOfferRenew(const QString &folder,bool on);
    // Why an order of these amounts (decimal text in coins) would be refused by the kill switch and
    // caps, before it is posted or taken; "" when it may go ahead. Nothing is recorded.
    Q_INVOKABLE QString evmOrderRefusal(int chainId,const QString &coinAmount,const QString &xmzAmount);
    // xmzAmount: empty to take all of the offer, else how much of a partial offer
    Q_INVOKABLE bool takeEvmOffer(const QString &listingId,const QString &xmzAmount=QString());
    // A swap of several offers (the simple Swap screen): [{id, xmz}] taken one after another as the
    // market allows (it runs one take at a time). False when the list is empty or not readable.
    Q_INVOKABLE bool takeEvmOffers(const QVariantList &takes);
    Q_PROPERTY(int pendingTakes READ pendingTakes NOTIFY evmMarketChanged)
    int pendingTakes() const {return m_takeQueue.size();}
    // The coin for `atoms` XMZ of a listing as the market shows it, at its price, rounded in the
    // maker's favour as the helper does; empty when the offer does not allow that amount
    static QString evmPartValue(const QVariantMap &listing,const QString &atoms);
    Q_INVOKABLE bool cancelEvmOffer(const QString &folder);

    // ---- Trading straight from the user's own wallets (the Monzero Wallet app; DexWalletKeyRing)
    // On: orders of the XMZ and XMR pairs against ETH, BNB, SOL and USDT trade from the wallet chosen
    // for that network. Each order asks the app for that wallet's key; the user confirms the order
    // there with the PIN or password. The key is kept for that order's trade only (sealed in its
    // folder for restarts) and refunds or claims need no PIN. Direct pairs keep the trade accounts.
    Q_PROPERTY(bool tradeFromWallets READ tradeFromWallets NOTIFY walletOrderChanged)
    Q_INVOKABLE void setTradeFromWallets(bool on);
    bool tradeFromWallets() const {return m_tradeFromWallets;}
    // The wallet each network trades from: {"ETH": {name, address}, "BNB": …, "SOL": …}
    Q_PROPERTY(QVariantMap tradeWallets READ tradeWallets NOTIFY walletOrderChanged)
    QVariantMap tradeWallets() const {return m_tradeWallets;}
    // name empty: none (orders on that network are refused with "create one first")
    Q_INVOKABLE void setTradeWallet(const QString &network,const QString &name,const QString &address);
    // The last order sent to Monzero Wallet for confirmation:
    // {state: asking|placing|placed|declined|failed, text, network, wallet, error}; {} none
    Q_PROPERTY(QVariantMap walletOrder READ walletOrder NOTIFY walletOrderChanged)
    QVariantMap walletOrder() const {return m_walletOrderView;}
    Q_INVOKABLE void clearWalletOrder();
    // ETH, BNB or SOL: the wallet a chain's (or USDT market's) coin is traded from
    static QString walletNetworkOf(qint64 chainId);
    Q_INVOKABLE QString walletNetworkFor(int chainId) const {return walletNetworkOf(chainId);}
    // Native only (main.cpp wires the Monzero Wallet bridge to these; never reachable from QML):
    // ask the app for a wallet's key for one order (true: asked); the app's send holds
    void setTradeKeyAsker(std::function<bool(const QString &network,const QString &wallet,const QString &order)> ask) {m_askTradeKey=std::move(ask);}
    void setTradeHoldsSink(std::function<void(const QVariantList &holds)> sink) {m_holdsSink=std::move(sink);}
    // The app's answer: state granted (keyHex set; it is wiped here) or declined/failed/expired (error)
    void tradeKeyAnswered(const QString &state,const QString &error,const QString &network,const QString &address,QByteArray &keyHex);
    // tests
    DexWalletKeyRing *walletKeyRing() {return &m_walletKeys;}
    void refreshWalletHolds();

    // Coin paid into the trade account that no trade or open offer needs goes back to the user's wallet
    Q_INVOKABLE bool returnEvmFunds(int chainId,const QString &address);
    // Monero (XMR) against ETH, BNB, SOL and USDT: the same offers and trades as the XMZ markets,
    // with the private side on the app's Monero wallets. By coin ("ETH", "USDT-BSC"), like
    // evmMarketStatus. Real XMR on the main network for BNB/XMR and USDT-BSC/XMR only (setUpXmrMarkets).
    QVariantMap xmrMarketStatus() const;
    Q_INVOKABLE bool refreshXmrOffers(const QString &coin);
    // side: "sell-xmz" (we sell XMR for the coin) or "buy-xmz", as the helper names both sides
    Q_INVOKABLE bool postXmrOffer(int chainId,const QString &side,const QString &coinAmount,const QString &xmrAmount,int lifetimeHours,const QString &minXmrAmount=QString(),bool renew=false);
    Q_INVOKABLE QString xmrOrderRefusal(int chainId,const QString &coinAmount,const QString &xmrAmount);
    // Writes and starts the XMR markets once both the XMZ markets and the Monero wallet run
    void setUpXmrMarkets();
    // Direct (coin <-> coin) trades: ETH, BNB and SOL against each other, no XMZ leg (see
    // DirectMarketJob). They use the same trade account per chain as the XMZ markets. On the main
    // networks they stay off until direct pairs are opened (MONZERO_DEX_DIRECT_MAINNET=1 tests).
    QVariantMap directMarketStatus() const;
    Q_INVOKABLE bool refreshDirectOffers();
    // Amounts as decimal text in coins; lifetime 1 hour to 31 days
    Q_INVOKABLE bool postDirectOffer(int givesChain,const QString &givesAmount,int wantsChain,const QString &wantsAmount,int lifetimeHours);
    // Why an order of these amounts would be refused by either coin's kill switch or caps; "" if none
    Q_INVOKABLE QString directOrderRefusal(int givesChain,const QString &givesAmount,int wantsChain,const QString &wantsAmount);
    Q_INVOKABLE bool takeDirectOffer(const QString &listingId);
    Q_INVOKABLE bool cancelDirectOffer(const QString &folder);
    // The taker's approval of its trade's terms (the commitment its trade shows); checked and
    // counted under both coins' limits first
    Q_INVOKABLE bool approveDirectTrade(const QString &folder,const QString &commitment);
    // After a direct trade: what it brought in goes to the user's own wallet
    Q_INVOKABLE bool payoutDirectTrade(const QString &folder,const QString &address);
    // Starts the direct market on this stage's chains (called with the XMZ markets)
    void setUpDirectMarket(const QJsonArray &relays,const QList<QPair<int,QString>> &chains);
    DirectMarketJob *directMarket() const {return m_direct;}
    // BTC/XMZ offers through the open relays (see BtcMarketJob). An agreed trade opens in the
    // trade setup review (reviewLitecoinTradeSetup / importLitecoinTradeSetup) like any other.
    bool configureBtcMarket(const QString &config);
    // The app's own XMZ trading wallet and per-trade swap wallets (see DexWalletService)
    bool configureDexWallets(const QString &root,const QString &walletRpc,const QString &walletRpcSha256,quint16 daemonPort,
                             const QString &networkFlag,const QString &helper,const QString &helperSha256);
    QVariantMap dexWalletStatus() const;
    DexWalletService *dexWallets() const {return m_dexWallets;}
    // The XMZ node the GUI uses ("host:port"): the XMZ trading wallets read the chain from it too
    // (before they start, or once no trade depends on them). A non-loopback node stays untrusted.
    // Ignored when MONZERO_DEX_XMZ_DAEMON_PORT pins the node (test rigs).
    Q_INVOKABLE bool setXmzNode(const QString &address);
    // The wallet RPC this app trades with is not installed (missing or quarantined): the Exchange
    // says so instead of waiting for trading to start
    void setDexWalletRpcMissing(const QString &path);
    void setXmrWalletRpcMissing(const QString &path);
    // The app's Monero (XMR) trading wallet: Monero's own wallet RPC (installed with the app) on a
    // Monero node (`host:port`; the project's own by default). Like the XMZ trading wallet, the
    // user moves XMR in and out of it; XMR trades lock from it and pay into it.
    bool configureXmrWallets(const QString &root,const QString &walletRpc,const QString &walletRpcSha256,const QString &node,
                             const QString &networkFlag,const QString &helper,const QString &helperSha256);
    QVariantMap xmrWalletStatus() const;
    DexWalletService *xmrWallets() const {return m_xmrWallets;}
    Q_INVOKABLE bool refreshXmrWallet();
    // Every trade of this wallet (XMZ and Monero pairs) as a CSV file in `folder` (a file: URL or a path):
    // monzero-dex-trades-<date>.csv; the answer comes as tradeHistoryExported
    Q_INVOKABLE bool exportTradeHistory(const QString &folder);
    // Send XMR from the trading wallet to `address` (a Monero address; amount in XMR, empty: everything)
    Q_INVOKABLE bool sendFromXmrWallet(const QString &address,const QString &amount);
    Q_INVOKABLE bool refreshDexWallet();
    // Unlocks this session's trade keys (ETH/BNB) from the Bitcoin or Litecoin light wallet's vault;
    // the password goes only to the vault helper and the keys stay in native memory until exit.
    Q_INVOKABLE bool unlockDexKeys(const QString &password);
    // One step for a new user: makes the app's own key wallet (a Bitcoin light wallet kept in the
    // app's data folder) if there is none, opens it and unlocks the trade keys with this password
    Q_INVOKABLE bool setUpTradingKeys(const QString &password);
    // Trading keys from the open XMZ wallet (the GUI's Wallet object; its spend key is read in native
    // code). True once unlocked; false (with keysMessage when useful) for another wallet than the
    // trading home wallet, a view-only or hardware wallet, or a device on trading-password keys.
    Q_INVOKABLE bool unlockDexKeysFromWallet(QObject *wallet);
    bool keysFromWallet() const;
    bool legacyTradingKeysExist() const;
    QString walletKeysMarkerPath() const;
    // Trade keys kept in a self-contained encrypted store (builds with no bundled light wallet)
    bool usingTradeKeyStore() const;
    QString tradeKeyStorePath() const;
    void applyUnlockedTradeKeys(QByteArray seed,QByteArray key,const QString &address);
    // Derive the EVM/Solana trade account through a market helper once the keys are unlocked and the
    // store holds no cached address. Markets are briefly busy on each 20s listings refresh, so this
    // waits (polling every 500ms up to a bound) for one to be free rather than failing on a busy one.
    void deriveTradeAccount(int attempt);
    // The key wallet's folder (app data). When it was made by another copy of the app, the review
    // of moving it to this copy's helper; approving it (its commitment) lets it be unlocked here.
    QString tradingKeysDirectory() const;
    QString tradingKeysWallet() const;
    Q_INVOKABLE QVariantMap reviewTradingKeysHelper() const;
    Q_INVOKABLE bool approveTradingKeysHelper(const QString &commitment);
    bool dexKeysReady() const {return !m_evmAccount.isEmpty();}
    // Send XMZ from the trading wallet to `address` (amount in XMZ as text; empty sends everything)
    Q_INVOKABLE bool sendFromDexWallet(const QString &address,const QString &amount);
    // The XMZ wallet trading XMZ returns to (empty until the user chose one); see DexEngine.cpp
    Q_INVOKABLE QString xmzHomeAddress() const;
    Q_INVOKABLE bool setXmzHomeAddress(const QString &address);
    // Sends trading XMZ (all when amount is empty) to the home address only; false without one
    Q_INVOKABLE bool returnXmzHome(const QString &amount);
    static bool validXmzHomeAddress(const QString &address);
    QVariantMap btcMarketStatus() const;
    Q_INVOKABLE bool refreshBtcOffers();
    Q_INVOKABLE bool postBtcOffer(const QString &side,const QString &btcAmount,const QString &xmzAmount,int lifetimeHours);
    Q_INVOKABLE bool takeBtcOffer(const QString &listingId);
    Q_INVOKABLE bool cancelBtcOffer(const QString &folder);
    // Atomic units from decimal text ("0.005", 18 places -> "5000000000000000"); empty if invalid
    static QString atomic(const QString &text,int places);
    Q_INVOKABLE bool requestBchNativeObservation();
    bool configureBchPublicationRepair(const QString &path);
    QVariantMap bchPublicationRepairStatus() const;
    Q_INVOKABLE bool requestBchPublicationRepairReview(const QString &stage);
    Q_INVOKABLE bool submitBchPublicationRepair(const QString &commitment);
    bool configureBchSuccessPreparation(const QString &path);
    QVariantMap bchSuccessPreparationStatus() const;
    Q_INVOKABLE bool submitBchSuccessPreparation(const QString &commitment);
    Q_INVOKABLE bool requestBchSuccessPreparationCheck();
    bool configureBchSuccessReleaseReview(const QString &path);
    QVariantMap bchSuccessReleaseReviewStatus() const;
    Q_INVOKABLE bool requestBchSuccessReleaseReview();
    bool configureBchSuccessSignedReleaseReview(const QString &path);
    QVariantMap bchSuccessSignedReleaseReviewStatus() const;
    Q_INVOKABLE bool requestBchSuccessSignedReleaseReview();
    bool configureBchSuccessSignatureReview(const QString &path);
    QVariantMap bchSuccessSignatureReviewStatus() const;
    Q_INVOKABLE bool requestBchSuccessSignatureReview();
    QVariantMap bchRefundProtectionStatus() const;
    QVariantMap bchRecoveryRetentionStatus() const;
    QVariantMap bchCancellationStatus() const;
    QVariantMap bchRefundReleaseStatus() const;
    Q_INVOKABLE bool requestBchFundingReceiptReview();
    Q_INVOKABLE bool requestBchNativePreparationReview();
    Q_INVOKABLE bool requestBchNativeRelayReview();
    Q_INVOKABLE bool requestBchNativeProofReview();
    Q_INVOKABLE bool requestBchRefundProtectionReview();
    Q_INVOKABLE bool requestBchRecoveryRetentionReview();
    Q_INVOKABLE bool requestBchCancellationReview();
    Q_INVOKABLE bool requestBchRefundReleaseReview();
    Q_INVOKABLE bool submitBchFundingReceipt(const QString &commitment);
    Q_INVOKABLE bool submitBchNativePreparation(const QString &commitment);
    Q_INVOKABLE bool submitBchNativeRelay(const QString &commitment);
    Q_INVOKABLE bool submitBchNativeProof(const QString &commitment);
    Q_INVOKABLE bool submitBchRefundProtection(const QString &commitment);
    Q_INVOKABLE bool submitBchRecoveryRetention(const QString &commitment);
    Q_INVOKABLE bool submitBchCancellation(const QString &commitment);
    Q_INVOKABLE bool submitBchRefundRelease(const QString &commitment);
    Q_INVOKABLE bool requestBchFundingReceiptCheck();
    Q_INVOKABLE bool requestBchNativePreparationCheck();
    Q_INVOKABLE bool requestBchNativeRelayCheck();
    Q_INVOKABLE bool requestBchNativeProofCheck();
    Q_INVOKABLE bool requestBchRefundProtectionCheck();
    Q_INVOKABLE bool requestBchRecoveryRetentionCheck();
    Q_INVOKABLE bool requestBchCancellationCheck();
    Q_INVOKABLE bool requestBchRefundReleaseCheck();
    bool configureBchAdmission(const QString &path);
    QVariantMap bchLightFundingStatus() const;
    Q_INVOKABLE bool useBchLightWallet();
    Q_INVOKABLE bool selectBchLightFundingSource();
    Q_INVOKABLE bool queryBchLightTerms();
    Q_INVOKABLE bool prepareBchLightFunding(const QString &feeAtomic,int confirmations=1);
    Q_INVOKABLE bool reopenBchLightFunding();
    Q_INVOKABLE bool reviewBchLightSignature();
    Q_INVOKABLE bool signBchLightFunding(const QString &commitment,const QString &password);
    Q_INVOKABLE bool reviewBchLightRecovery();
    Q_INVOKABLE bool retainBchLightRecovery(const QString &commitment);
    Q_INVOKABLE bool reviewBchLightSend();
    Q_INVOKABLE bool sendBchLightFunding(const QString &commitment);
    Q_INVOKABLE bool observeBchLightFunding();
    Q_INVOKABLE bool reviewBchLightRetry();
    Q_INVOKABLE bool retryBchLightFunding(const QString &commitment);
    Q_INVOKABLE bool reconcileBchLightAcknowledgement();
    QVariantMap bchAdmissionStatus() const;
    Q_INVOKABLE bool requestBchAdmissionReview();
    Q_INVOKABLE bool submitBchAdmission(const QString &commitment);
    Q_INVOKABLE bool requestBchAdmissionCheck();
    bool configureLitecoinApp(const QString &path,const QString &expectedDigest=QString());
    QVariantMap litecoinAppStatus() const;
    QVariantMap litecoinFundingStatus() const;
    QVariantMap litecoinPaymentStatus() const;
    Q_INVOKABLE bool requestLitecoinPhaseCheck(const QString &phase);
    QVariantMap litecoinRedemptionStatus() const;
    bool configureLitecoinRedemption(const QString &path);
    Q_INVOKABLE bool reviewLitecoinRedemptionTransaction();
    Q_INVOKABLE bool submitLitecoinRedemptionTransaction(const QString &commitment);
    Q_INVOKABLE bool checkLitecoinRedemptionTransaction();
    QVariantMap litecoinJournalStatus() const;
    QVariantMap litecoinNegotiationStatus() const;
    Q_INVOKABLE bool startLitecoinRedemption(const QString &approvedFundingTxid);
    bool attachLitecoinNegotiation(LitecoinNegotiationSession *session);
#ifdef MONZERO_DEX_TESTING
    bool dropLitecoinTransportForTesting();
    int litecoinReconnectsForTesting() const;
#endif
    bool startLitecoinRecovery(const QByteArray &reservedPsbt);
    void retryLitecoinRecoveryStart(int attemptsLeft);
    void stepTradingKeysSetup();
    void endTradingKeysSetup(const QString &message);
    QVariantMap litecoinLightFundingStatus() const;
    Q_INVOKABLE bool useLitecoinLightWallet();
    Q_INVOKABLE bool queryLitecoinLightTerms();
    Q_INVOKABLE bool prepareLitecoinLightFunding(const QString &feeAtomic,int confirmations=1);
    Q_INVOKABLE bool reopenLitecoinLightFunding();
    Q_INVOKABLE bool resumeLitecoinLightRecovery();
    Q_INVOKABLE bool reviewLitecoinLightSignature();
    Q_INVOKABLE bool signLitecoinLightFunding(const QString &commitment,const QString &password);
    Q_INVOKABLE bool reviewLitecoinLightSend();
    Q_INVOKABLE bool sendLitecoinLightFunding(const QString &commitment);
    Q_INVOKABLE bool observeLitecoinLightFunding();
    Q_INVOKABLE bool reviewLitecoinLightRetry();
    Q_INVOKABLE bool retryLitecoinLightFunding(const QString &commitment);
    bool configureLitecoinReservation(const QString &path,const QString &journalPath);
    QVariantMap litecoinReservationStatus() const;
    Q_INVOKABLE bool prepareLitecoinReservation();
    Q_INVOKABLE bool checkLitecoinRecoverySpend(const QString &operation);
    Q_INVOKABLE bool reviewLitecoinRecoverySpend(const QString &operation);
    Q_INVOKABLE bool submitLitecoinRecoverySpend(const QString &commitment);
    Q_INVOKABLE bool reviewLitecoinLockFunding();
    Q_INVOKABLE bool submitLitecoinLockFunding(const QString &commitment);
    bool configureLitecoinJournal(const QString &path);
    Q_INVOKABLE bool requestLitecoinJournalCheck();
    Q_INVOKABLE bool requestLitecoinStartReview();
    Q_INVOKABLE bool submitLitecoinStart(const QString &commitment);
    // Operator kill switch and caps; consulted only before starting a new trade.
    DexRiskControl *riskControl() const {return m_riskControl;}
    DexRiskControl *evmRiskControl() const {return m_evmRiskControl;}
    // The signed control document for the EVM network is loaded when the trade binds its chain.
    void setEvmControlFile(const QString &path) {m_evmControlFile=path;}
    // Public edition: signed EVM control documents are fetched from <base><network>.json over HTTPS
    void setEvmControlUrlBase(const QString &base) {m_evmControlUrlBase=base;}
    QVariantMap dexRiskStatus() const;
    // Empty when the configured Litecoin start may proceed; otherwise a user-facing reason.
    QString litecoinStartRefusal() const;
    // Trade folders: reopen the single active Litecoin trade for this network,
    // or the requested one. Returns false only on a rejected requested trade or
    // a configuration failure; zero or several candidates load nothing.
    bool openTradeFolders(const QString &root,const QString &requestedTradeId=QString());
    Q_INVOKABLE QVariantMap reviewLitecoinTradeSetup(const QString &appPath);
    Q_INVOKABLE bool importLitecoinTradeSetup(const QString &appPath,const QString &commitment,bool confirmed);
    bool registerConfiguredLitecoinApp(const QString &root,const QString &appPath);

    QVariantList tradeFolders() const {return m_tradeFolders;}
    QString loadedTradeId() const {return m_loadedTradeId;}
    // Marks the loaded trade closed so it is not reopened automatically. The
    // folder and every file are kept; --dex-trade <id> can still reopen it.
    Q_INVOKABLE bool closeLoadedTrade(bool confirmed);
    Q_INVOKABLE bool requestLitecoinRefundReview(bool retransmit);
    Q_INVOKABLE bool requestLitecoinPayoutReview(bool retransmit);
    Q_INVOKABLE bool restoreLitecoinRecoveredWallet();
    Q_INVOKABLE bool openLitecoinRecoveredWallet();
    Q_INVOKABLE bool checkLitecoinRecoveredWallet();
    Q_INVOKABLE bool prepareLitecoinPayout();
    Q_INVOKABLE bool prepareLitecoinRefund();
    Q_INVOKABLE bool prepareLitecoinFunding();
    Q_INVOKABLE bool requestLitecoinFundingReview(bool retransmit);
    Q_INVOKABLE bool checkLitecoinFunding();
    Q_INVOKABLE bool submitLitecoinFunding(const QString &commitment);
    Q_INVOKABLE bool submitLitecoinRefund(const QString &commitment);
    Q_INVOKABLE bool checkLitecoinRefund();
    Q_INVOKABLE bool submitLitecoinPayout(const QString &commitment);
    Q_INVOKABLE bool checkLitecoinPayout();
    QVariantMap nativeFeePreview() const;
    QVariantMap nativeWalletStatus() const;
    QVariantMap nativeRecoveryStatus() const;
    QVariantMap nativeQuoteReview() const;
    QVariantMap nativeQuoteStatus() const;
    bool attachNativeQuoteCoordinator(NativeQuoteCoordinator *coordinator);
    Q_INVOKABLE bool approveNativeQuote(const QString &commitmentHex);
    // Read-only presentation attachment, native startup only. Does not take
    // ownership, launch RPC, unlock a wallet, or enable trading.
    bool attachSwapWalletSession(SwapWalletSession *session);
    Q_INVOKABLE bool cancelNativeWalletOperation();
    Q_INVOKABLE bool requestNativeRecoveryCheck();
    Q_INVOKABLE bool requestNativeFeePreview(const QString &destination, const QString &amountXmz);
    // Native backend integration only; deliberately not invokable from QML.
    NativeFeePreviewController *feePreviewController() const { return m_feePreviewController; }

    Q_INVOKABLE QVariantMap createLocalOffer(const QString &pair, const QString &side,
                                            const QString &amount, const QString &price,
                                            int lifetimeSeconds);
    Q_INVOKABLE QVariantList localOffers() const;
    QVariantMap readResearchMarket(const QString &path) const;
    Q_INVOKABLE bool refreshResearchMarket(const QString &path);
    bool researchMarketBusy() const { return m_researchBusy; }
    Q_INVOKABLE bool cancelLocalOffer(const QString &id);
    Q_INVOKABLE bool signLocalOffer(const QString &id);
    Q_INVOKABLE bool publishOffer(const QString &id);
    Q_INVOKABLE bool validateOffer(const QVariantMap& offerData) const;
    Q_INVOKABLE bool matchOffers(const QString& buyOfferId, const QString& sellOfferId);
    Q_INVOKABLE QVariantMap previewOrder(const QString &pair, const QString &side,
                                         const QString &amount, const QString &price,
                                         const QString &externalMinerFee) const;
    Q_INVOKABLE bool canTransition(OfferState from, OfferState to) const;
    Q_INVOKABLE bool canTransition(const QString &from, const QString &to) const;
    // Listed markets support unsigned research previews only.
    Q_INVOKABLE QStringList supportedPairs() const;
    Q_INVOKABLE QVariantMap marketInfo(const QString &pair) const;
    Q_INVOKABLE QVariantMap fundingPlan(const QString &payCoin, const QString &receiveCoin,
                                       const QString &unlockedXmz, const QString &protocolFeeXmz,
                                       const QString &networkFeeXmz, const QString &xmzPrincipal) const;
    Q_INVOKABLE QVariantMap selfTest() const;
    Q_INVOKABLE QVariantMap activationReadiness(const QString &pair, const QVariantMap &evidence) const;

signals:
    void bchAdmissionChanged();
    void bchLightFundingChanged();
    void bchFundingReceiptChanged();
    void bchNativePreparationChanged();
    void bchNativeRelayChanged();
    void bchNativeProofChanged();
    void bchNativeObservationChanged();
    void evmTradeChanged();
    void evmMarketChanged();
    void directMarketChanged();
    void btcMarketChanged();
    void dexWalletChanged();
    void xmrWalletChanged();
    // path: the file written ("" when it failed); error: why it failed
    void tradeHistoryExported(const QString &path,int rows,const QString &error);
    void bchSuccessReleaseReviewChanged();
    void bchSuccessSignedReleaseReviewChanged();
    void bchSuccessSignatureReviewChanged();
    void bchSuccessPreparationChanged();
    void bchPublicationRepairChanged();
    void bchRefundProtectionChanged();
    void bchRecoveryRetentionChanged();
    void bchCancellationChanged();
    void bchPunishmentChanged();
    void bchRefundWalletChanged();
    void dexRiskChanged();
    void tradeFoldersChanged();
    void bchRefundReleaseChanged();
    void litecoinLightChanged();
    void lightWalletsChanged();
    void bchPreparationChanged();
    void bchFundingChanged();
    void litecoinStateChanged();
    void litecoinJournalChanged();
    void litecoinNegotiationChanged();
    void litecoinReservationChanged();
    void litecoinRedemptionChanged();
    void nativeFeePreviewChanged();
    void nativeWalletStatusChanged();
    void nativeRecoveryStatusChanged();
    void nativeQuoteReviewChanged();
    void researchMarketReady(const QVariantMap &snapshot);
    void researchMarketBusyChanged();
    void offerCreated(const QString& id, const QString& pair);
    void offerCancelled(const QString& id);
    void offerMatched(const QString& buyId, const QString& sellId);
    void errorOccurred(const QString& error);
    void walletOrderChanged();

private:
    QByteArray m_xmzTradingSpendKeyHex;   // the XMZ trading wallet's key, derived from the home wallet
    bool m_walletKeysApplied=false;
    quint64 m_tradingRestoreHeight=0;
    void makeTradingWalletWhenWaiting();
    bool litecoinOperationAllowed();
    bool litecoinLightFundingAllowed(bool peerRequired=false);
    bool litecoinLightFundingSelected() const;
    bool litecoinAppBusy() const;
    QVariantMap litecoinAppView(QVariantMap value) const;
    LitecoinJournalJob *litecoinFundingJob() const;
    LitecoinJournalJob *litecoinPaymentJob() const;
    LitecoinJournalJob *m_ltcFunding=nullptr,*m_ltcPayment=nullptr;
    LitecoinPeerStartup *m_ltcAppPeer=nullptr;
    QMap<QString,QByteArray> m_ltcAppSources;
    bool m_ltcAppFailed=false;
    BchFundingReceiptJob *m_bchFundingReceipt;
    BchNativePreparationJob *m_bchNativePreparation;
    BchNativeRelayJob *m_bchNativeRelay;
    BchNativeProofJob *m_bchNativeProof;
    BchNativeObservationJob *m_bchNativeObservation;
    EvmTradeJob *m_evmTrade;      // the trade on the trade card: one of m_evmJobs, or m_evmIdle
    QTimer *m_evmTicker;
    EvmTradeJob *m_evmIdle=nullptr;   // never configured: shown when no trade is open
    QList<EvmTradeJob*> m_evmJobs;    // the open trades, oldest first
    QList<EvmTradeJob*> m_evmRound;   // the trades still to step in this round (one helper run at a time)
    QSet<QString> m_evmFinished,m_evmReported,m_evmSeenRunning;
    static constexpr int MaxEvmTrades=8;
    EvmTradeJob *evmJobFor(const QString &tradeDir) const;
    bool evmJobsBusy() const;
    void evmJobChanged(EvmTradeJob *job);
    void retireEvmJob(EvmTradeJob *job);
    void stepNextEvmJob();
    bool approveEvmJob(EvmTradeJob *job,const QString &commitment);
    bool m_autoApprove=true;
    QVariantMap m_ownWallets;
    QList<QPair<QString,QString>> m_takeQueue;   // {listing id, amount ("" = whole)} still to take
    // Trading from the user's own wallets (see setTradeFromWallets)
    DexWalletKeyRing m_walletKeys;
    bool m_tradeFromWallets=false,m_walletKeysScanned=false,m_takingQueued=false;
    QVariantMap m_tradeWallets,m_walletOrderView;
    struct WalletOrder {bool active=false;QString network,wallet,address,text;std::function<int(DexWalletKeys &)> place;DexWalletKeys keys;int tries=0;};
    WalletOrder m_walletOrder;
    DexWalletKeys m_queueKeys;   // a swap of several offers: one confirmation for all its takes
    std::function<bool(const QString &,const QString &,const QString &)> m_askTradeKey;
    std::function<void(const QVariantList &)> m_holdsSink;
    QTimer *m_holdTimer=nullptr;
    bool walletMode(qint64 chainId) const {return m_tradeFromWallets && !walletNetworkOf(DexChains_helperChain(chainId)).isEmpty();}
    static qint64 DexChains_helperChain(qint64 chainId);
    // place: 1 placed, 0 failed (m_marketMessage says why), -1 busy (tried again shortly)
    bool askWalletOrder(const QString &network,const QString &text,std::function<int(DexWalletKeys &)> place);
    void placeWalletOrder();
    void setWalletOrderState(const QString &state,const QString &error=QString());
    QString walletOrderText(EvmMarketJob *job,bool weBuy,const QString &wei,const QString &atoms,const QString &tail) const;
    int m_takeTries=0;
    void takeNextQueued();
    QSet<QString> m_autoTried;
    QSet<QString> m_evmFresh;         // trades agreed in this session (approved automatically); resumed ones wait for the user        // commitments approved automatically once (a refusal is not retried)
    QString m_evmSeedFile,m_evmControlFile,m_evmBoundNetwork,m_evmStartRefusal;
    void stepEvmTrade();
    QHash<int,EvmMarketJob*> m_evmMarkets;   // by chain id
    QHash<int,EvmMarketJob*> m_xmrMarkets;   // Monero markets, by chain id (market id for USDT)
    QList<QPair<int,QString>> m_marketChains; // this stage's markets and their nodes (set with the XMZ markets)
    QList<EvmMarketJob*> allMarkets() const {return m_evmMarkets.values()+m_xmrMarkets.values();}
    DirectMarketJob *m_direct=nullptr;
    QString m_directMessage;
    QSet<QString> m_directRecorded;   // direct trades already counted in the trade-limit ledger
    // Kill switch and caps of both coins of a direct trade (units as decimal digits)
    QString directRefusal(const QString &ledgerId,qint64 givesChain,const QString &givesUnits,qint64 wantsChain,const QString &wantsUnits);
    void recordDirectStarts();
    DexExchangeFeed *m_exchangeFeed=nullptr;
public:
    QObject *exchangeFeed() const;
private:
    EvmMarketJob *evmMarketFor(const QString &tradeDir) const;
    EvmMarketJob *evmMarketForCoin(const QString &coin) const;
    QByteArray m_evmSwapSeedHex,m_evmKeyHex;
    QTimer *m_marketTicker;
    QString m_marketMessage,m_evmControlUrlBase;
    void bindEvmNetwork(const QString &network);
    void stepEvmMarket();
    BtcMarketJob *m_btcMarket=nullptr;
    DexWalletService *m_dexWallets=nullptr;
    DexWalletService *m_xmrWallets=nullptr;
    QString m_evmAccount,m_keysMessage;
    bool m_keysPasswordWrong=false;   // m_keysMessage is about the password (not another failure)
    QString m_xmzNodeHost;quint16 m_xmzNodePort=0;   // asked for before the trading wallets were configured
    QString m_dexRpcMissing,m_xmrRpcMissing;
    bool dexWalletsIdle() const;
    QMetaObject::Connection m_accountsConn;   // one-shot: the store path pulls the EVM address from the helper
    bool m_keysBusy=false;
    QString m_keysSetupPassword;
    int m_keysSetupSteps=0;
    QTimer *m_btcTicker=nullptr;
    QString m_btcMessage;
    QString btcOfferRefusal(const QString &sats,const QString &atoms);
    void evmOfferAgreed(EvmMarketJob *job,const QString &tradeDir);
    // After a restart: reopen the trades that were running when the app closed
    void resumeEvmTrades();
    // Agreed trades over the limit wait here and open as others finish
    QList<QPair<QPointer<EvmMarketJob>,QString>> m_evmWaiting;
    void openWaitingEvmTrade();
    bool m_evmResumed=false;
    // Kill switch and caps for an offer before it is posted or taken (nothing is recorded)
    QString evmOfferRefusal(qint64 chainId,const QString &valueWei,const QString &xmzAtoms);
    QByteArray evmSeed() const;
    BchSuccessReleaseReviewJob *m_bchSuccessReleaseReview;
    BchSuccessReleaseReviewJob *m_bchSuccessSignedReleaseReview;
    BchSuccessReleaseReviewJob *m_bchSuccessSignatureReview;
    BchSuccessPreparationJob *m_bchSuccessPreparation;
    BchPublicationRepairJob *m_bchPublicationRepair;
    BchRefundProtectionJob *m_bchRefundProtection;
    BchRecoveryRetentionJob *m_bchRecoveryRetention;
    BchCancellationJob *m_bchCancellation;
    BchPunishmentJob *m_bchPunishment;
    BchRefundWalletJob *m_bchRefundWallet;
    QPointer<SwapWalletRpcProcess> m_bchRefundWalletOwner;
    QPointer<SwapWalletRpcProcess> m_bchRefundWalletService;
    DexRiskControl *m_riskControl,*m_evmRiskControl;
    QString m_tradeRoot,m_loadedTradeId;
    QVariantList m_tradeFolders;
    QVariantMap m_ltcSetupReview;
    qint64 m_ltcSetupReviewTime=0;
    QTimer *m_bchRefundWalletServiceAttach=nullptr;
    QString m_bchRefundWalletServiceState="unconfigured",m_bchRefundWalletServiceBch,m_bchRefundWalletServiceObserver;
    int m_bchRefundWalletServiceAttempts=0;
    BchRefundReleaseJob *m_bchRefundRelease;
    BchAdmissionJob *m_bchAdmission;
    BchLightFundingController *m_bchLightFunding;
    QJsonObject m_bchLightContext;
    bool m_bchLightBinding=false;
    bool bchLightFundingAllowed() const;
    bool bchOperationIdle() const;
    QVariantMap successReviewStatus(BchSuccessReleaseReviewJob *job) const;
    void advanceBchStartupChecks();
    QStringList m_bchStartupChecks;
    LitecoinLightJob *m_ltcLight;
    // Light wallet of the deployment's swap chain (Litecoin or Bitcoin).
    LitecoinLightJob *swapLight() const;
    QHash<QString,LitecoinLightJob*> m_lightWallets;
    QString m_lightSetupHelper,m_lightSetupDigest;
    QVariantMap m_lightSetupNotices;
    void rememberLightWallet(const QString &coin,const QString &directory);
    BchPreparationJob *m_bchPreparation;
    BchFundingJob *m_bchFunding;
    LitecoinJournalJob *m_ltcJournal;
    LitecoinReservationJob *m_ltcReservation;
    LitecoinLightFundingController *m_ltcLightFunding;
    QByteArray m_ltcRecoveryPending;   // prepared funding PSBT whose recovery exchange has not started yet
    LitecoinRedemptionJob *m_ltcRedemption;
    QPointer<LitecoinNegotiationSession> m_ltcNegotiation;
    NativeFeePreviewController *m_feePreviewController;
    QPointer<SwapWalletSession> m_walletSession;
    QPointer<NativeQuoteCoordinator> m_quoteCoordinator;
    bool m_sessionWasAttached = false;
    QFutureWatcher<QVariantMap> *m_researchWatcher;
    bool m_researchBusy = false;
    QVariantList m_localOffers;
    static bool parseAtomic(const QString &text, int decimals, quint64 &value);
    static QString formatAtomic(quint64 value, int decimals);
};
#endif
