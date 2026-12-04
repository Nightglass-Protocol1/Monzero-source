// Copyright (c) 2014-2024, The Monzero Project
//
// All rights reserved.
//
// Redistribution and use in source and binary forms, with or without modification, are
// permitted provided that the following conditions are met:
//
// 1. Redistributions of source code must retain the above copyright notice, this list of
//    conditions and the following disclaimer.
//
// 2. Redistributions in binary form must reproduce the above copyright notice, this list
//    of conditions and the following disclaimer in the documentation and/or other
//    materials provided with the distribution.
//
// 3. Neither the name of the copyright holder nor the names of its contributors may be
//    used to endorse or promote products derived from this software without specific
//    prior written permission.
//
// THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS" AND ANY
// EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES OF
// MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL
// THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
// SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO,
// PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
// INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT,
// STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF
// THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.

import QtQml.Models 2.2
import QtQuick 2.9
import QtQuick.Window 2.0
import QtQuick.Controls 1.1
import QtQuick.Controls.Styles 1.1
import QtQuick.Dialogs 1.2
import QtGraphicalEffects 1.0

import FontAwesome 1.0

import moneroComponents.Network 1.0
import moneroComponents.Wallet 1.0
import moneroComponents.WalletManager 1.0
import moneroComponents.PendingTransaction 1.0
import moneroComponents.NetworkType 1.0
import moneroComponents.Settings 1.0
import moneroComponents.P2PoolManager 1.0

import "components"
import "components" as MonzeroComponents
import "components/effects" as MonzeroEffects
import "pages/merchant" as MonzeroMerchant
import "wizard"
import "js/Utils.js" as Utils
import "js/Windows.js" as Windows
import "version.js" as Version

ApplicationWindow {
    id: appWindow
    signal gracefulShutdownComplete()
    title: "Monzero" +
        (persistentSettings.displayWalletNameInTitleBar && walletName
        ? " - " + walletName
        : "")
    minimumWidth: 750
    minimumHeight: 450

    property var currentItem
    property var previousActiveFocusItem
    property bool hideBalanceForced: false
    property bool ctrlPressed: false
    property alias persistentSettings : persistentSettings
    property string accountsDir: !persistentSettings.portable ? moneroAccountsDir : persistentSettings.portableFolderName + "/wallets"
    property var currentWallet;
    property bool disconnected: currentWallet ? currentWallet.disconnected : false
    property var transaction;
    property var walletPassword
    property int restoreHeight:0
    property bool daemonSynced: false
    property bool walletSynced: false
    // A finished wallet refresh that left the wallet behind the node without any progress means
    // the node does not give it blocks (another network's node, a Monero node, get_blocks
    // failing). Two in a row (about 20 s) and the sidebar says so instead of a stale status.
    property bool walletRefreshFinished: false
    property int walletRefreshHeight: -1
    property int walletStalledRefreshes: 0
    readonly property bool walletSyncStalled: walletStalledRefreshes >= 2
    property int maxWindowHeight: (isAndroid || isIOS)? screenAvailableHeight : (screenAvailableHeight < 900)? 720 : 800;
    property bool daemonRunning: !persistentSettings.useRemoteNode && !disconnected
    property int daemonStartStopInProgress: 0
    readonly property bool localNodeCheckInProgress: localNodeStartup.pending
    property alias toolTip: toolTip
    property string walletName
    property bool viewOnly: false
    property bool foundNewBlock: false
    property bool qrScannerEnabled: (typeof builtWithScanner != "undefined") && builtWithScanner
    property int blocksToSync: 1
    property int firstBlockSeen
    property bool isMining: false
    property double miningHashRate: 0
    property int walletMode: persistentSettings.walletMode
    property var cameraUi
    property bool androidCloseTapped: false;
    property int userLastActive;  // epoch
    // Default daemon addresses. Use the IPv4 literal, not "localhost": the embedded node binds its
    // RPC on 127.0.0.1 only, while on Windows "localhost" resolves to ::1 (IPv6) first, so the
    // wallet silently fails to connect and the balance never refreshes even though the node is
    // synced. 127.0.0.1 behaves identically to localhost on Linux.
    readonly property string localDaemonAddress : "127.0.0.1:" + getDefaultDaemonRpcPort(persistentSettings.nettype)
    property string currentDaemonAddress;
    onCurrentDaemonAddressChanged: dexFollowXmzNode(currentDaemonAddress)

    // The DEX's XMZ trading wallets use the node the user chose. Only a mainnet node: the published
    // DEX trades on mainnet, and a testnet/stagenet wallet must not move its trading wallets there.
    function dexFollowXmzNode(address) {
        if (typeof dexEngine === "undefined" || !dexEngine || typeof dexEngine.setXmzNode !== "function")
            return;
        if (parseInt(persistentSettings.nettype) !== NetworkType.MAINNET || !address)
            return;
        if (!dexEngine.setXmzNode(address))
            console.log("DEX trading wallets keep their node; not usable: " + address);
    }
    property int disconnectedEpoch: 0
    // Room the node needs in its data folder, in GB. The XMZ chain was 0.09 GB at height 42,492
    // (2026-12-01); these leave room for years of growth (the old 270/110 were Monero's sizes).
    property int estimatedBlockchainSize: persistentSettings.pruneBlockchain ? 5 : 10 // GB
    property alias viewState: rootItem.state
    property string prevSplashText;
    property bool splashDisplayedBeforeButtonRequest;
    property bool themeTransition: false
    property int backgroundSyncType: Wallet.BackgroundSync_Off;
    property bool isQuitting: false

    // fiat price conversion (off by default). The only source is monzero.org/markets/xmz.php: the
    // last XMZ/USDT trade on NoirTrade, where XMZ trades. It is quoted in USD only, as no market
    // gives an XMZ/EUR price. The old Kraken (no XMZ pair), CoinGecko (Monero's price) and
    // CryptoCompare ("XMZ" there is another coin) sources reported wrong or no prices.
    // The currency keys keep their old "xmr" names so saved settings still match.
    property real fiatPrice: 0
    readonly property string fiatPriceDefaultProvider: "monzero"
    property var fiatPriceAPIs: {
        return {
            "monzero": {
                "xmrusd": "https://monzero.org/markets/xmz.php"
            }
        }
    }
    property var fiatPriceProviderNames: { return { "monzero": "monzero.org (NoirTrade)" } }

    // true if wallet ever synchronized
    property bool walletInitialized : false

    // Current selected address / subaddress / (Receive/Account page)
    property var current_address
    property var current_address_label: "Primary"
    property int current_subaddress_table_index: 0

    function showPageRequest(page) {
        middlePanel.state = page
        leftPanel.selectItem(page)
    }

    function lock() {
        if (currentWallet && currentWallet.getBackgroundSyncType() != Wallet.BackgroundSync_Off) {
            appWindow.showProcessingSplash(qsTr("Locking..."));
            currentWallet.startBackgroundSync()
            return;
        }

        passwordDialog.onRejectedCallback = function() { appWindow.showWizard(); }
        passwordDialog.onAcceptedCallback = function() {
            if(walletPassword === passwordDialog.password)
                passwordDialog.close();
            else 
                passwordDialog.showError(qsTr("Wrong password") + translationManager.emptyString);
        }
        passwordDialog.open(usefulName(persistentSettings.wallet_path));
    }

    // True while a text field or text area has the keyboard focus
    function isTextInputFocused() {
        var item = appWindow.activeFocusItem;
        return !!item && typeof item.selectAll === "function" && item.cursorPosition !== undefined;
    }

    function sequencePressed(obj, seq) {
        if(seq === undefined || !leftPanel.enabled)
            return
        if(seq === "Ctrl") {
            ctrlPressed = true
            return
        }

        // Ctrl+A in a text field is select-all, not the Assets page
        if(seq === "Ctrl+A" && isTextInputFocused()) return

        // lock wallet on demand
        if(seq === "Ctrl+L" && !passwordDialog.visible) lock()
        if(seq === "Ctrl+S") middlePanel.state = "Transfer"
        else if(seq === "Ctrl+R") middlePanel.state = "Receive"
        else if(seq === "Ctrl+H") middlePanel.state = "History"
        else if(seq === "Ctrl+B") middlePanel.state = "AddressBook"
        else if(seq === "Ctrl+E") middlePanel.state = "Settings"
        else if(seq === "Ctrl+D") middlePanel.state = "Advanced"
        else if(seq === "Ctrl+T") middlePanel.state = "Account"
        else if(seq === "Ctrl+A") middlePanel.state = "Assets"
        else if(seq === "Ctrl+Tab" || seq === "Alt+Tab") {
            /*
            if(middlePanel.state === "Transfer") middlePanel.state = "Receive"
            else if(middlePanel.state === "Receive") middlePanel.state = "TxKey"
            else if(middlePanel.state === "TxKey") middlePanel.state = "SharedRingDB"
            else if(middlePanel.state === "SharedRingDB") middlePanel.state = "History"
            else if(middlePanel.state === "History") middlePanel.state = "AddressBook"
            else if(middlePanel.state === "AddressBook") middlePanel.state = "Mining"
            else if(middlePanel.state === "Mining") middlePanel.state = "Sign"
            else if(middlePanel.state === "Sign") middlePanel.state = "Settings"
            */
            if(middlePanel.state === "Settings") middlePanel.state = "Account"
            else if(middlePanel.state === "Account") middlePanel.state = "Transfer"
            else if(middlePanel.state === "Transfer") middlePanel.state = "AddressBook"
            else if(middlePanel.state === "AddressBook") middlePanel.state = "Receive"
            else if(middlePanel.state === "Receive") middlePanel.state = "History"
            else if(middlePanel.state === "History") middlePanel.state = "Advanced"
            else if(middlePanel.state === "Advanced") middlePanel.state = "Settings"
        } else if(seq === "Ctrl+Shift+Backtab" || seq === "Alt+Shift+Backtab") {
            /*
            if(middlePanel.state === "Settings") middlePanel.state = "Sign"
            else if(middlePanel.state === "Sign") middlePanel.state = "Mining"
            else if(middlePanel.state === "Mining") middlePanel.state = "AddressBook"
            else if(middlePanel.state === "AddressBook") middlePanel.state = "History"
            else if(middlePanel.state === "History") middlePanel.state = "SharedRingDB"
            else if(middlePanel.state === "SharedRingDB") middlePanel.state = "TxKey"
            else if(middlePanel.state === "TxKey") middlePanel.state = "Receive"
            else if(middlePanel.state === "Receive") middlePanel.state = "Transfer"
            */
            if(middlePanel.state === "Settings") middlePanel.state = "Advanced"
            else if(middlePanel.state === "Advanced") middlePanel.state = "History"
            else if(middlePanel.state === "History") middlePanel.state = "Receive"
            else if(middlePanel.state === "Receive") middlePanel.state = "AddressBook"
            else if(middlePanel.state === "AddressBook") middlePanel.state = "Transfer"
            else if(middlePanel.state === "Transfer") middlePanel.state = "Account"
            else if(middlePanel.state === "Account") middlePanel.state = "Settings"
        }

        if (middlePanel.state !== "Advanced") updateBalance();

        leftPanel.selectItem(middlePanel.state)
    }

    function sequenceReleased(obj, seq) {
        if(seq === "Ctrl")
            ctrlPressed = false
    }

    function mousePressed(obj, mouseX, mouseY) {}
    function mouseReleased(obj, mouseX, mouseY) {}

    function loadPage(page) {
        middlePanel.state = page;
        leftPanel.selectItem(page);
    }

    function openWallet(prevState) {
        passwordDialog.onAcceptedCallback = function() {
            walletPassword = passwordDialog.password;
            initialize();
        }
        passwordDialog.onRejectedCallback = function() {
            if (prevState) {
                appWindow.viewState = prevState;
            }
            if (wizard.wizardState == "wizardOpenWallet1") {
                wizard.wizardStateView.wizardOpenWallet1View.pageRoot.forceActiveFocus();
            }
        };
        passwordDialog.open(usefulName(persistentSettings.wallet_path));
    }

    function initialize() {
        console.log("initializing..")

        // Use stored log level
        if (persistentSettings.logLevel == 5)
          walletManager.setLogCategories(persistentSettings.logCategories)
        else
          walletManager.setLogLevel(persistentSettings.logLevel)

        // Reload transfer page with translations enabled
        middlePanel.transferView.onPageCompleted();

        // If currentWallet exists, we're just switching daemon - close/reopen wallet
        if (typeof currentWallet !== "undefined" && currentWallet !== null) {
            console.log("Daemon change - closing " + currentWallet)
            closeWallet();
        } else if (!walletInitialized) {
            // set page to transfer if not changing daemon
            middlePanel.state = "Transfer";
            leftPanel.selectItem(middlePanel.state)
        }

        // Local daemon settings
        walletManager.setDaemonAddressAsync(localDaemonAddress);

        // enable timers
        userInActivityTimer.running = true;

        // wallet already opened with wizard, we just need to initialize it
        var wallet_path = persistentSettings.wallet_path;
        if(isIOS)
            wallet_path = appWindow.accountsDir + wallet_path;
        // console.log("opening wallet at: ", wallet_path, "with password: ", appWindow.walletPassword);
        console.log("opening wallet at: ", wallet_path, ", network type: ", persistentSettings.nettype == NetworkType.MAINNET ? "mainnet" : persistentSettings.nettype == NetworkType.TESTNET ? "testnet" : "stagenet");

        this.onWalletOpening();
        walletManager.openWalletAsync(
            wallet_path,
            walletPassword,
            persistentSettings.nettype,
            persistentSettings.kdfRounds);
    }

    function gracefulQuit() {
        if (isQuitting)
            return;
        isQuitting = true;
        closeWallet(function() {
            gracefulShutdownComplete();
        })
    }

    function closeWallet(callback) {

        // Disconnect all listeners
        if (typeof currentWallet === "undefined" || currentWallet === null) {
            if (callback) {
                callback();
            }
            return;
        }

        currentWallet.heightRefreshed.disconnect(onHeightRefreshed);
        currentWallet.refreshed.disconnect(onWalletRefresh)
        currentWallet.updated.disconnect(onWalletUpdate)
        currentWallet.backgroundSyncSetup.disconnect(onBackgroundSyncSetup)
        currentWallet.backgroundSyncStarted.disconnect(onBackgroundSyncStarted)
        currentWallet.backgroundSyncStopped.disconnect(onBackgroundSyncStopped)
        currentWallet.newBlock.disconnect(onWalletNewBlock)
        currentWallet.moneySpent.disconnect(onWalletMoneySent)
        currentWallet.moneyReceived.disconnect(onWalletMoneyReceived)
        currentWallet.unconfirmedMoneyReceived.disconnect(onWalletUnconfirmedMoneyReceived)
        currentWallet.transactionCreated.disconnect(onTransactionCreated)
        currentWallet.assetIssuanceCreated.disconnect(onAssetIssuanceCreated)
        currentWallet.assetIssuanceFailed.disconnect(onAssetIssuanceFailed)
        currentWallet.assetTransferCreated.disconnect(onAssetTransferCreated)
        currentWallet.assetTransferFailed.disconnect(onAssetTransferFailed)
        currentWallet.connectionStatusChanged.disconnect(onWalletConnectionStatusChanged)
        currentWallet.deviceButtonRequest.disconnect(onDeviceButtonRequest);
        currentWallet.deviceButtonPressed.disconnect(onDeviceButtonPressed);
        currentWallet.walletPassphraseNeeded.disconnect(onWalletPassphraseNeededWallet);
        currentWallet.transactionCommitted.disconnect(onTransactionCommitted);
        middlePanel.paymentClicked.disconnect(handlePayment);
        middlePanel.sweepUnmixableClicked.disconnect(handleSweepUnmixable);
        middlePanel.getProofClicked.disconnect(handleGetProof);
        middlePanel.checkProofClicked.disconnect(handleCheckProof);

        appWindow.walletName = "";
        currentWallet = undefined;

        appWindow.showProcessingSplash(qsTr("Closing wallet..."));
        if (callback) {
            walletManager.closeWalletAsync(function() {
                hideProcessingSplash();
                callback();
            });
        } else {
            walletManager.closeWallet();
            hideProcessingSplash();
        }
    }

    function connectWallet(wallet) {
        currentWallet = wallet
        resetWalletSyncWatch();
        // A wallet without its own spend key (view-only, hardware) cannot give trading keys
        dexKeylessWallet = wallet.viewOnly === true || (typeof wallet.isHwBacked === "function" && wallet.isHwBacked())
        Qt.callLater(dexUnlockFromWallet)

        walletName = usefulName(wallet.path)

        viewOnly = currentWallet.viewOnly;
        backgroundSyncType = currentWallet.getBackgroundSyncType();

        // New wallets saves the testnet flag in keys file.
        if(persistentSettings.nettype != currentWallet.nettype) {
            console.log("Using network type from keys file")
            persistentSettings.nettype = currentWallet.nettype;
        }

        // connect handlers
        currentWallet.heightRefreshed.connect(onHeightRefreshed);
        currentWallet.refreshed.connect(onWalletRefresh)
        currentWallet.updated.connect(onWalletUpdate)
        currentWallet.backgroundSyncSetup.connect(onBackgroundSyncSetup)
        currentWallet.backgroundSyncStarted.connect(onBackgroundSyncStarted)
        currentWallet.backgroundSyncStopped.connect(onBackgroundSyncStopped)
        currentWallet.newBlock.connect(onWalletNewBlock)
        currentWallet.moneySpent.connect(onWalletMoneySent)
        currentWallet.moneyReceived.connect(onWalletMoneyReceived)
        currentWallet.unconfirmedMoneyReceived.connect(onWalletUnconfirmedMoneyReceived)
        currentWallet.transactionCreated.connect(onTransactionCreated)
        currentWallet.assetIssuanceCreated.connect(onAssetIssuanceCreated)
        currentWallet.assetIssuanceFailed.connect(onAssetIssuanceFailed)
        currentWallet.assetTransferCreated.connect(onAssetTransferCreated)
        currentWallet.assetTransferFailed.connect(onAssetTransferFailed)
        currentWallet.connectionStatusChanged.connect(onWalletConnectionStatusChanged)
        currentWallet.deviceButtonRequest.connect(onDeviceButtonRequest);
        currentWallet.deviceButtonPressed.connect(onDeviceButtonPressed);
        currentWallet.walletPassphraseNeeded.connect(onWalletPassphraseNeededWallet);
        currentWallet.transactionCommitted.connect(onTransactionCommitted);
        currentWallet.proxyAddress = Qt.binding(persistentSettings.getWalletProxyAddress);
        middlePanel.paymentClicked.connect(handlePayment);
        middlePanel.sweepUnmixableClicked.connect(handleSweepUnmixable);
        middlePanel.getProofClicked.connect(handleGetProof);
        middlePanel.checkProofClicked.connect(handleCheckProof);

        persistentSettings.restore_height = currentWallet.walletCreationHeight;

        console.log("Recovering from seed: ", persistentSettings.is_recovering)
        console.log("restore Height", persistentSettings.restore_height)

        if (persistentSettings.useRemoteNode) {
            const remoteNode = remoteNodesModel.currentRemoteNode();
            currentDaemonAddress = remoteNode.address;
            resetWalletSyncWatch();
            currentWallet.setDaemonLogin(remoteNode.username, remoteNode.password);
        } else {
            currentDaemonAddress = localDaemonAddress;
        }

        console.log("initializing with daemon address: ", currentDaemonAddress)
        currentWallet.initAsync(
            currentDaemonAddress,
            isTrustedDaemon(),
            0,
            persistentSettings.is_recovering,
            persistentSettings.is_recovering_from_device,
            persistentSettings.restore_height,
            persistentSettings.getWalletProxyAddress());

        // save wallet keys in case wallet settings have been changed in the init
        currentWallet.setPassword(walletPassword);
    }

    function isTrustedDaemon() {
        return appWindow.walletMode >= 2 && (!persistentSettings.useRemoteNode || remoteNodesModel.currentRemoteNode().trusted);
    }

    function usefulName(path) {
        // arbitrary "short enough" limit
        if (path.length < 32)
            return path
        return path.replace(/.*[\/\\]/, '').replace(/\.keys$/, '')
    }

    function getUnlockedBalance() {
        if(!currentWallet){
            return 0
        }
        return currentWallet.unlockedBalance()
    }

    function updateBalance() {
        if (!currentWallet)
            return;

        var balance = "?.??";
        var balanceU = "?.??";
        if(!hideBalanceForced && !persistentSettings.hideBalance){
            balance = walletManager.displayAmount(currentWallet.balance());
            balanceU = walletManager.displayAmount(currentWallet.unlockedBalance());
        }

        if (persistentSettings.fiatPriceEnabled) {
            appWindow.fiatApiUpdateBalance(balance);
        }

        leftPanel.minutesToUnlock = (balance !== balanceU) ? currentWallet.history.minutesToUnlock : "";
        leftPanel.balanceString = balance
        leftPanel.balanceUnlockedString = balanceU
        if (middlePanel.state === "Account") {
            middlePanel.accountView.balanceAllText = walletManager.displayAmount(appWindow.currentWallet.balanceAll()) + " XMZ";
            middlePanel.accountView.unlockedBalanceAllText = walletManager.displayAmount(appWindow.currentWallet.unlockedBalanceAll()) + " XMZ";
        }
    }

    function onUriHandler(uri){
        if (uri && (uri.startsWith("monzero://") || uri.startsWith("monzero:"))) {
            const normalizedUri = uri.replace("monzero://", "monzero:");
            const parsed = walletManager.parse_uri_to_object(normalizedUri);

            if (parsed.error) {
                console.log("Invalid Monzero URI: " + parsed.error);
            } else {
                middlePanel.transferView.sendTo(
                    parsed.address || "",
                    parsed.payment_id || "",
                    parsed.tx_description || "",
                    parsed.amount || ""
                );

                appWindow.raise();
                appWindow.show();
            }
        }
    }

    MonzeroComponents.LocalNodeStartup {
        id: localNodeStartup
        wallet: currentWallet || null
        manager: daemonManager
        enabled: appWindow.walletMode >= 2
        useRemoteNode: persistentSettings.useRemoteNode
        startInProgress: appWindow.daemonStartStopInProgress !== 0
        nettype: persistentSettings.nettype
        dataDir: persistentSettings.blockchainDataDir
        flags: persistentSettings.daemonFlags
        onStartRequested: appWindow.startDaemon(flags)
    }

    function onWalletConnectionStatusChanged(status){
        console.log("Wallet connection status changed " + status)
        middlePanel.updateStatus();
        leftPanel.networkStatus.connected = status
        if (status == Wallet.ConnectionStatus_Disconnected) {
            firstBlockSeen = 0;
            resetWalletSyncWatch();
        }

        // Independent of walletInitialized: a Connecting notification can
        // arrive before the first Disconnected notification on Windows.
        if (status === Wallet.ConnectionStatus_Disconnected) localNodeStartup.checkDisconnected();
        // initialize transaction history once wallet is initialized first time;
        if (!walletInitialized) {
            currentWallet.history.refresh(currentWallet.currentSubaddressAccount)
            walletInitialized = true

            // check if daemon was already mining and add mining logo if true
            if (miningEnabled && (!persistentSettings.useRemoteNode || persistentSettings.allowRemoteNodeMining)) {
                middlePanel.advancedView.miningView.update();
            }
        }
    }

    function onDeviceButtonRequest(code){
        if (txConfirmationPopup.visible) {
            txConfirmationPopup.bottomTextAnimation.running = true
            if (!txConfirmationPopup.errorText.visible) {
                txConfirmationPopup.bottomText.text  = qsTr("Please confirm transaction on the device...") + translationManager.emptyString;
            } else {
                txConfirmationPopup.bottomText.text  = qsTr("Please proceed to the device...") + translationManager.emptyString;
            }
        } else {
            prevSplashText = splash.messageText;
            splashDisplayedBeforeButtonRequest = splash.visible;
            appWindow.showProcessingSplash(qsTr("Please proceed to the device..."));
        }
    }

    function onDeviceButtonPressed(){
        if (txConfirmationPopup.visible) {
            txConfirmationPopup.bottomTextAnimation.running = false;
            txConfirmationPopup.bottomText.text  = qsTr("Signing transaction in the device...") + translationManager.emptyString;
        } else {
            if (splashDisplayedBeforeButtonRequest){
                appWindow.showProcessingSplash(prevSplashText);
            } else {
                hideProcessingSplash();
            }
        }
    }

    function onWalletOpening(){
        appWindow.showProcessingSplash(qsTr("Opening wallet ..."));
    }

    function onWalletOpened(wallet) {
        hideProcessingSplash();
        walletName = usefulName(wallet.path)
        console.log(">>> wallet opened: " + wallet)
        if (wallet.status !== Wallet.Status_Ok) {
            // try to resolve common wallet cache errors automatically
            switch (wallet.errorString) {
                case "basic_string::_M_replace_aux":
                case "std::bad_alloc":
                    walletManager.clearWalletCache(wallet.path);
                    walletPassword = passwordDialog.password;
                    appWindow.initialize();
                    console.error("Repairing wallet cache with error: ", wallet.errorString);
                    appWindow.showStatusMessage(qsTr("Repairing incompatible wallet cache. Resyncing wallet."),6);
                    return;
                default:
                    // opening with password but password doesn't match
                    console.error("Error opening wallet with password: ", wallet.errorString);
                    passwordDialog.showError(qsTr("Couldn't open wallet: ") + wallet.errorString);
                    console.log("closing wallet async : " + wallet.address)
                    closeWallet();
                    return;
            }
        }

        // Don't allow opening background wallets in the GUI
        if (wallet.isBackgroundWallet()) {
            passwordDialog.onCancel();
            appWindow.showStatusMessage(qsTr("Can't open background wallets in the GUI"),6);
            console.log("closing background wallet");
            closeWallet();
            return;
        }

        // wallet opened successfully, subscribing for wallet updates
        connectWallet(wallet)

        // Force switch normal view
        rootItem.state = "normal";

        // Process queued IPC command
        if(typeof IPC !== "undefined" && IPC.queuedCmd().length > 0){
            var queuedCmd = IPC.queuedCmd();
            if(/^\w+:\/\/(.*)$/.test(queuedCmd)) appWindow.onUriHandler(queuedCmd); // uri
        }
    }

    function onWalletPassphraseNeededManager(on_device){
        onWalletPassphraseNeeded(walletManager, on_device)
    }

    function onWalletPassphraseNeededWallet(on_device){
        onWalletPassphraseNeeded(currentWallet, on_device)
    }

    function onWalletPassphraseNeeded(handler, on_device){
        hideProcessingSplash();

        console.log(">>> wallet passphrase needed: ")
        devicePassphraseDialog.onAcceptedCallback = function(passphrase) {
            handler.onPassphraseEntered(passphrase, false, false);
            appWindow.onWalletOpening();
        }
        devicePassphraseDialog.onWalletEntryCallback = function() {
            handler.onPassphraseEntered("", true, false);
            appWindow.onWalletOpening();
        }
        devicePassphraseDialog.onRejectedCallback = function() {
            handler.onPassphraseEntered("", false, true);
            appWindow.onWalletOpening();
        }

        devicePassphraseDialog.open(on_device)
    }

    function onWalletUpdate(stoppedBackgroundSync) {
        if (!currentWallet)
            return;

        console.log(">>> wallet updated")
        updateBalance();
        // Update history if new block found since last update or background sync was just stopped
        if(foundNewBlock || stoppedBackgroundSync) {
            if (foundNewBlock)
                console.log("New block found - updating history")
            foundNewBlock = false;
            currentWallet.history.refresh(currentWallet.currentSubaddressAccount)

            if(middlePanel.state == "History")
                middlePanel.historyView.update();
        }
    }

    function onBackgroundSyncSetup() {
        console.log(">>> background sync setup");
        hideProcessingSplash();
        if (currentWallet.status !== Wallet.Status_Ok) {
            console.error("Error setting up background sync: ", currentWallet.errorString);
            appWindow.showStatusMessage(currentWallet.errorString, 5);
            return;
        }
        appWindow.backgroundSyncType = currentWallet.getBackgroundSyncType();
    }

    function onBackgroundSyncStarted() {
        console.log(">>> background sync started");
        hideProcessingSplash();
        var started = currentWallet.status === Wallet.Status_Ok;
        if (!started) {
            console.error("Error starting background sync: ", currentWallet.errorString);
            appWindow.showStatusMessage(currentWallet.errorString, 5);
        }

        passwordDialog.onRejectedCallback = function() { appWindow.showWizard(); }
        passwordDialog.onAcceptedCallback = function() {
            if(walletPassword === passwordDialog.password) {
                if (currentWallet && started) {
                    appWindow.showProcessingSplash(qsTr("Unlocking..."));
                    currentWallet.stopBackgroundSync(walletPassword);
                } else {
                    passwordDialog.close();
                }
            } else {
                passwordDialog.showError(qsTr("Wrong password") + translationManager.emptyString);
            }
        }
        passwordDialog.open(usefulName(persistentSettings.wallet_path), "", "", "", started);
    }

    function onBackgroundSyncStopped() {
        console.log(">>> background sync stopped");
        var stopped = currentWallet.status === Wallet.Status_Ok;
        if (!stopped) {
            hideProcessingSplash();
            console.error("Error stopping background sync: ", currentWallet.errorString);

            // If there is an error stopping background sync, the spend key
            // won't be loaded and the wallet will be in a broken state. Don't
            // let the user continue normal wallet operations in this state.
            passwordDialog.showError(qsTr("Error stopping background sync: ") + currentWallet.errorString);
            return;
        }

        onWalletUpdate(stopped);
        hideProcessingSplash();
        passwordDialog.close();
    }

    function connectRemoteNode() {
        console.log("connecting remote node");

        p2poolManager.exit();
        p2poolManager.getStatus();

        const callback = function() {
            persistentSettings.useRemoteNode = true;
            const remoteNode = remoteNodesModel.currentRemoteNode();
            currentDaemonAddress = remoteNode.address;
            resetWalletSyncWatch();
            currentWallet.setDaemonLogin(remoteNode.username, remoteNode.password);
            currentWallet.initAsync(
                currentDaemonAddress,
                isTrustedDaemon(),
                0,
                false,
                false,
                0,
                persistentSettings.getWalletProxyAddress());
            walletManager.setDaemonAddressAsync(currentDaemonAddress);
        };

        if (typeof daemonManager != "undefined" && daemonRunning) {
            showDaemonIsRunningDialog(callback);
        } else {
            callback();
        }
    }

    function disconnectRemoteNode() {
        if (typeof currentWallet === "undefined" || currentWallet === null)
            return;

        console.log("disconnecting remote node");

        p2poolManager.exit();
        p2poolManager.getStatus();

        persistentSettings.useRemoteNode = false;
        currentDaemonAddress = localDaemonAddress
        currentWallet.setDaemonLogin("", "");
        currentWallet.initAsync(
            currentDaemonAddress,
            isTrustedDaemon(),
            0,
            false,
            false,
            0,
            persistentSettings.getWalletProxyAddress());
        walletManager.setDaemonAddressAsync(currentDaemonAddress);
        firstBlockSeen = 0;
        resetWalletSyncWatch();
    }

    function resetWalletSyncWatch() {
        walletRefreshFinished = false;
        walletRefreshHeight = -1;
        walletStalledRefreshes = 0;
    }

    function onHeightRefreshed(bcHeight, dCurrentBlock, dTargetBlock) {
        // Daemon fully synced
        // TODO: implement onDaemonSynced or similar in wallet API and don't start refresh thread before daemon is synced
        // targetBlock = currentBlock = 1 before network connection is established.
        if (firstBlockSeen == 0 && dTargetBlock != 1) {
            firstBlockSeen = dCurrentBlock;
        }
        daemonSynced = dCurrentBlock >= dTargetBlock && dTargetBlock != 1
        walletSynced = bcHeight >= dTargetBlock

        if (walletRefreshFinished) {
            walletRefreshFinished = false;
            walletStalledRefreshes = Utils.stalledRefreshCount(walletStalledRefreshes, daemonSynced, walletSynced, walletRefreshHeight, bcHeight);
            walletRefreshHeight = bcHeight;
            if (walletSyncStalled)
                console.log("wallet refresh made no progress at height " + bcHeight + " of " + dTargetBlock + " (" + walletStalledRefreshes + " times)");
        }

        // Update progress bars
        leftPanel.progressBar.warning = false;
        if(!daemonSynced) {
            leftPanel.daemonProgressBar.updateProgress(dCurrentBlock,dTargetBlock, dTargetBlock-firstBlockSeen);
            leftPanel.progressBar.updateProgress(0,dTargetBlock, dTargetBlock, qsTr("Waiting for daemon to sync"));
        } else {
            leftPanel.daemonProgressBar.updateProgress(dCurrentBlock,dTargetBlock, 0, qsTr("Daemon is synchronized (%1)").arg(dCurrentBlock.toFixed(0)));
            var refreshError = currentWallet && currentWallet.refreshError ? currentWallet.refreshError : "";
            if (walletSyncStalled || refreshError !== "") {
                leftPanel.progressBar.updateProgress(bcHeight, dTargetBlock, Math.max(blocksToSync, dTargetBlock - bcHeight),
                    refreshError !== "" ? qsTr("Wallet not syncing: %1").arg(refreshError) : qsTr("Wallet not syncing: node sends no blocks"));
                leftPanel.progressBar.warning = true;
            } else if(walletSynced) {
                leftPanel.progressBar.updateProgress(bcHeight,dTargetBlock,dTargetBlock-bcHeight, qsTr("Wallet is synchronized"))
            } else {
                // Behind the node: show the blocks left, never an old "synchronized"
                leftPanel.progressBar.updateProgress(bcHeight, dTargetBlock, Math.max(blocksToSync, dTargetBlock - bcHeight));
            }
        }

        // Update wallet sync progress
        leftPanel.isSyncing = !disconnected && !daemonSynced;
        // Update transfer page status
        middlePanel.updateStatus();

        // Refresh is succesfull if blockchain height > 1
        if (bcHeight > 1){
            // recovering from seed is finished after first refresh
            if(persistentSettings.is_recovering) {
                persistentSettings.is_recovering = false
            }
            if (persistentSettings.is_recovering_from_device) {
                persistentSettings.is_recovering_from_device = false;
            }
        }

        checkRestoreHeightAboveChain(dTargetBlock);
        noticeTradingWalletXmz();

        // Update history on every refresh if it's empty
        if(currentWallet.history.count == 0)
            currentWallet.history.refresh(currentWallet.currentSubaddressAccount)

        onWalletUpdate();
    }

    // A restore height above the network's height means the wallet never scans the blocks that paid
    // it: the balance reads 0 although the coins are on the chain. Wallets restored "from a date" in
    // v1.3.12 and older got such a height (the Monero formula gave ~3.7 million for any 2026 date).
    // Once per wallet and session, offer to rescan from block 0; nothing is sent, only the cache rebuilt.
    property string restoreHeightCheckedFor: ""
    function checkRestoreHeightAboveChain(networkHeight) {
        if (!currentWallet || !daemonSynced || networkHeight <= 1)
            return;
        if (restoreHeightCheckedFor === persistentSettings.wallet_path)
            return;
        restoreHeightCheckedFor = persistentSettings.wallet_path;
        var start = currentWallet.walletCreationHeight;
        if (start <= networkHeight + 720)
            return;
        confirmationDialog.title = qsTr("Your balance may be missing coins") + translationManager.emptyString;
        confirmationDialog.text = qsTr("This wallet starts looking for its coins at block %1, but the Monzero network is only at block %2. "
                                       + "Coins it received before that are not shown, so the balance can read 0.\n\n"
                                       + "Rescan from block 0 now? Nothing is sent; the wallet only reads the chain again (this can take a while). "
                                       + "The old wallet cache file is renamed, not deleted.").arg(start.toFixed(0)).arg(networkHeight.toFixed(0))
                               + translationManager.emptyString;
        confirmationDialog.icon = StandardIcon.Warning;
        confirmationDialog.onAcceptedCallback = function() {
            currentWallet.walletCreationHeight = 0;
            // the restore height lives in the .keys file: setting the password rewrites it
            currentWallet.setPassword(appWindow.walletPassword);
            appWindow.closeWallet(function() {
                walletManager.clearWalletCache(persistentSettings.wallet_path);
                walletManager.openWalletAsync(persistentSettings.wallet_path, appWindow.walletPassword,
                                              persistentSettings.nettype, persistentSettings.kdfRounds);
            });
        };
        confirmationDialog.onRejectedCallback = null;
        confirmationDialog.open();
    }

    function onWalletRefresh() {
        console.log(">>> wallet refreshed")

        // Daemon connected
        leftPanel.networkStatus.connected = currentWallet ? currentWallet.connected() : Wallet.ConnectionStatus_Disconnected

        if (currentWallet) {
            walletRefreshFinished = true;
            currentWallet.refreshHeightAsync();
        }
    }

    function startDaemon(flags){
        if (!currentWallet || persistentSettings.useRemoteNode || daemonStartStopInProgress !== 0) return;
        daemonStartStopInProgress = 1;

        // Pause refresh while starting daemon
        currentWallet.pauseRefresh();

        // Every automatically managed local node downloads the blockchain,
        // including simple mode; bootstrap is only a temporary RPC fallback.
        const noSync = false;
        const bootstrapNodeAddress = effectiveBootstrapNode();
        console.log("local node: bootstrap " + (bootstrapNodeAddress || "none"));
        daemonManager.start(flags, persistentSettings.nettype, persistentSettings.blockchainDataDir, bootstrapNodeAddress, noSync, persistentSettings.pruneBlockchain);
    }

    // Monzero's own public node (restricted RPC). While the local node downloads the blockchain it
    // answers the wallet's requests through this node (the daemon's bootstrap mode), so a new
    // wallet shows its balance straight away instead of 0 until the whole chain is synced.
    function monzeroPublicNode() {
        return parseInt(persistentSettings.nettype) === NetworkType.MAINNET ? "node.monzero.org:6175" : "";
    }

    // The bootstrap node the local node uses: the one the user set; "none" for none; otherwise
    // (blank, or "auto" which finds nothing unless some node advertises itself) Monzero's node
    function effectiveBootstrapNode() {
        const chosen = persistentSettings.bootstrapNodeAddress;
        if (chosen === "none") return "";
        if (chosen !== "" && chosen !== "auto") return chosen;
        return monzeroPublicNode() || (persistentSettings.walletMode < 2 ? "auto" : chosen);
    }

    function stopDaemon(callback, splash){
        daemonStartStopInProgress = 2;
        if (splash) {
            appWindow.showProcessingSplash(qsTr("Waiting for daemon to stop..."));
        }
        p2poolManager.exit()
        daemonManager.stopAsync(persistentSettings.nettype, persistentSettings.blockchainDataDir, function(result) {
            daemonStartStopInProgress = 0;
            if (splash) {
                hideProcessingSplash();
            }
            if (callback) callback(result);
        });
    }

    function onDaemonStarted(){
        console.log("daemon started");
        daemonStartStopInProgress = 0;
        if (currentWallet) {
            currentWallet.connected(true);
            // resume refresh
            currentWallet.startRefresh();
        }
        // resume simplemode connection timer
        appWindow.disconnectedEpoch = Utils.epoch();
    }
    function onDaemonStopped(){
        if (currentWallet) {
            currentWallet.connected(true);
        }
    }

    function onDaemonStartFailure(error) {
        console.log("daemon start failed");
        daemonStartStopInProgress = 0;
        // resume refresh
        currentWallet.startRefresh();
        informationPopup.title = qsTr("Daemon failed to start") + translationManager.emptyString;
        informationPopup.text  = error + ".\n\n" + qsTr("Please check your wallet and daemon log for errors. You can also try to start %1 manually.").arg((isWindows)? "monzerod.exe" : "monzerod")
        informationPopup.icon  = StandardIcon.Critical
        informationPopup.onCloseCallback = null
        informationPopup.open();
    }

    function onWalletNewBlock(blockHeight, targetHeight) {
        // Update progress bar
        var remaining = targetHeight - blockHeight;
        if(blocksToSync < remaining) {
            blocksToSync = remaining;
        }

        leftPanel.progressBar.updateProgress(blockHeight,targetHeight, blocksToSync);

        // If wallet is syncing, daemon is already synced
        leftPanel.daemonProgressBar.updateProgress(1,1,0,qsTr("Daemon is synchronized"));

        foundNewBlock = true;
    }

    function onWalletMoneyReceived(txId, amount) {
        // refresh transaction history here
        console.log("Confirmed money found")
        // history refresh is handled by walletUpdated
        currentWallet.history.refresh(currentWallet.currentSubaddressAccount) // this will refresh model
        currentWallet.subaddress.refresh(currentWallet.currentSubaddressAccount)

        if(middlePanel.state == "History")
            middlePanel.historyView.update();
    }

    function onWalletUnconfirmedMoneyReceived(txId, amount) {
        // refresh history
        console.log("unconfirmed money found")
        currentWallet.history.refresh(currentWallet.currentSubaddressAccount);

        if(middlePanel.state == "History")
            middlePanel.historyView.update();
    }

    function onWalletMoneySent(txId, amount) {
        // refresh transaction history here
        console.log("monero sent found")
        currentWallet.history.refresh(currentWallet.currentSubaddressAccount); // this will refresh model

        if(middlePanel.state == "History")
            middlePanel.historyView.update();
    }

    function walletsFound() {
        if (persistentSettings.wallet_path.length > 0) {
            if(isIOS)
                return walletManager.walletExists(appWindow.accountsDir + persistentSettings.wallet_path);
            else
                return walletManager.walletExists(persistentSettings.wallet_path);
        }
        return false;
    }

    // Auto-sell of mined XMZ (the user turned it on): mined coins move from this wallet to its own DEX
    // trading wallet without a confirmation dialog. Only that destination and only the asked amount.
    property var dexAutoTx: null    // {address, atoms, stage: "creating" | "committing", pt, done(ok, txids, error)}
    function dexAutoSend(address, atoms, done) {
        if (dexAutoTx || !currentWallet || currentWallet.viewOnly || txConfirmationPopup.visible) return false
        if (typeof dexEngine === "undefined" || !dexEngine || address !== (dexEngine.dexWalletStatus || {}).address) return false
        dexAutoTx = { address: address, atoms: atoms, stage: "creating", pt: null, done: done }
        currentWallet.createTransactionAsync([address], "", [walletManager.displayAmount(atoms)], 15, PendingTransaction.Priority_Default)
        return true
    }
    function dexAutoFinish(ok, txids, error) {
        var a = dexAutoTx
        dexAutoTx = null
        if (a && a.done) a.done(ok, txids || [], error || "")
    }

    function onTransactionCreated(pendingTransaction, addresses, paymentId, mixinCount) {
        if (dexAutoTx && dexAutoTx.stage === "creating") {
            var a = dexAutoTx
            if (pendingTransaction.status !== PendingTransaction.Status_Ok || pendingTransaction.txCount == 0
                    || addresses.length !== 1 || addresses[0] !== a.address || Number(pendingTransaction.amount) !== Number(a.atoms)) {
                var why = pendingTransaction.errorString || "the transfer did not match"
                currentWallet.disposeTransaction(pendingTransaction)
                dexAutoFinish(false, [], why)
                return
            }
            a.stage = "committing"; a.pt = pendingTransaction
            currentWallet.commitTransactionAsync(pendingTransaction)
            return
        }
        console.log("Transaction created");
        txConfirmationPopup.bottomText.text = "";
        transaction = pendingTransaction;
        // validate address;
        if (transaction.status !== PendingTransaction.Status_Ok) {
            console.error("Can't create transaction: ", transaction.errorString);
            if (currentWallet.connected() == Wallet.ConnectionStatus_WrongVersion) {
                txConfirmationPopup.errorText.text  = qsTr("Can't create transaction: Wrong daemon version: ") + transaction.errorString
            } else {
                txConfirmationPopup.errorText.text  = qsTr("Can't create transaction: ") + transaction.errorString
            }
            // deleting transaction object, we don't want memleaks
            currentWallet.disposeTransaction(transaction);

        } else if (transaction.txCount == 0) {
            console.error("Can't create transaction: ", transaction.errorString);
            txConfirmationPopup.errorText.text   = qsTr("No unmixable outputs to sweep") + translationManager.emptyString
            // deleting transaction object, we don't want memleaks
            currentWallet.disposeTransaction(transaction);
        } else {
            console.log("Transaction created, amount: " + walletManager.displayAmount(transaction.amount)
                    + ", fee: " + walletManager.displayAmount(transaction.fee));

            // here we update txConfirmationPopup
            txConfirmationPopup.transactionAmount = Utils.removeTrailingZeros(walletManager.displayAmount(transaction.amount));
            txConfirmationPopup.transactionFee = Utils.removeTrailingZeros(walletManager.displayAmount(transaction.fee));
            txConfirmationPopup.confirmButton.text = viewOnly ? qsTr("Save as file") : qsTr("Confirm") + translationManager.emptyString;
            txConfirmationPopup.confirmButton.rightIcon = viewOnly ? "" : "qrc:///images/rightArrow.png"
        }
    }

    function onAssetIssuanceFailed(message) {
        txConfirmationPopup.bottomTextAnimation.running = false;
        txConfirmationPopup.bottomText.text = "";
        txConfirmationPopup.errorText.text = qsTr("Can't create asset issuance: ") + message + translationManager.emptyString;
    }

    function onAssetIssuanceCreated(pendingTransaction, assetId) {
        txConfirmationPopup.bottomTextAnimation.running = false;
        txConfirmationPopup.bottomText.text = "";
        transaction = pendingTransaction;
        if (transaction.status !== PendingTransaction.Status_Ok) {
            txConfirmationPopup.errorText.text = qsTr("Can't create asset issuance: ") + transaction.errorString + translationManager.emptyString;
            currentWallet.disposeTransaction(transaction);
            transaction = null;
            return;
        }
        txConfirmationPopup.assetId = assetId;
        txConfirmationPopup.transactionAmount = Utils.removeTrailingZeros(walletManager.displayAmount(transaction.amount));
        txConfirmationPopup.transactionFee = Utils.removeTrailingZeros(walletManager.displayAmount(transaction.fee));
        txConfirmationPopup.confirmButton.text = qsTr("Confirm issuance") + translationManager.emptyString;
        txConfirmationPopup.confirmButton.rightIcon = "qrc:///images/rightArrow.png";
    }

    function handleAssetIssuance(request) {
        txConfirmationPopup.clearFields();
        txConfirmationPopup.assetIssuance = true;
        txConfirmationPopup.assetSummary = qsTr("Issue %1 atomic units with %2 display decimals")
            .arg(request.atomicSupply).arg(request.displayDecimals) + translationManager.emptyString;
        txConfirmationPopup.recipients = [{"address": request.recipientAddress, "amount": request.atomicSupply}];
        txConfirmationPopup.bottomText.text = qsTr("Creating asset issuance transaction...") + translationManager.emptyString;
        txConfirmationPopup.open();
        currentWallet.createAssetIssuanceAsync(
            request.assetType, request.atomicSupply, request.displayDecimals,
            request.metadataHash, request.metadataReference,
            request.collectionId, request.recipientAddress, 0,
            PendingTransaction.Priority_Low);
    }

    function onAssetTransferFailed(message) {
        txConfirmationPopup.bottomTextAnimation.running = false;
        txConfirmationPopup.bottomText.text = "";
        const label = txConfirmationPopup.assetBurn ? qsTr("Can't create asset burn: ") : qsTr("Can't create asset transfer: ");
        txConfirmationPopup.errorText.text = label + message + translationManager.emptyString;
    }

    function onAssetTransferCreated(pendingTransaction) {
        txConfirmationPopup.bottomTextAnimation.running = false;
        txConfirmationPopup.bottomText.text = "";
        transaction = pendingTransaction;
        if (transaction.status !== PendingTransaction.Status_Ok) {
            const label = txConfirmationPopup.assetBurn ? qsTr("Can't create asset burn: ") : qsTr("Can't create asset transfer: ");
            txConfirmationPopup.errorText.text = label + transaction.errorString + translationManager.emptyString;
            currentWallet.disposeTransaction(transaction);
            transaction = null;
            return;
        }
        txConfirmationPopup.transactionAmount = Utils.removeTrailingZeros(walletManager.displayAmount(transaction.amount));
        txConfirmationPopup.transactionFee = Utils.removeTrailingZeros(walletManager.displayAmount(transaction.fee));
        txConfirmationPopup.confirmButton.text = (txConfirmationPopup.assetBurn ? qsTr("Confirm burn") : qsTr("Confirm transfer")) + translationManager.emptyString;
        txConfirmationPopup.confirmButton.rightIcon = "qrc:///images/rightArrow.png";
    }

    function handleAssetTransfer(request) {
        txConfirmationPopup.clearFields();
        txConfirmationPopup.assetTransfer = true;
        txConfirmationPopup.assetId = request.assetId;
        txConfirmationPopup.assetSummary = qsTr("Transfer %1 atomic units").arg(request.atomicAmount) + translationManager.emptyString;
        txConfirmationPopup.recipients = [{"address": request.recipientAddress, "amount": request.atomicAmount}];
        txConfirmationPopup.bottomText.text = qsTr("Creating asset transfer transaction...") + translationManager.emptyString;
        txConfirmationPopup.open();
        currentWallet.createAssetTransferAsync(
            request.assetId, request.recipientAddress, request.atomicAmount, "", 0,
            PendingTransaction.Priority_Low);
    }

    function handleAssetBurn(request) {
        txConfirmationPopup.clearFields();
        txConfirmationPopup.assetBurn = true;
        txConfirmationPopup.assetId = request.assetId;
        txConfirmationPopup.assetSummary = qsTr("Permanently destroy %1 atomic units").arg(request.atomicAmount) + translationManager.emptyString;
        const selfAddress = currentWallet.address(currentWallet.currentSubaddressAccount, 0);
        txConfirmationPopup.recipients = [{"address": selfAddress, "amount": request.atomicAmount}];
        txConfirmationPopup.bottomText.text = qsTr("Creating asset burn transaction...") + translationManager.emptyString;
        txConfirmationPopup.open();
        currentWallet.createAssetTransferAsync(
            request.assetId, selfAddress, "", request.atomicAmount, 0,
            PendingTransaction.Priority_Low);
    }

    function getDisplayAmountTotal(recipients) {
        const amounts = recipients.map(function (recipient) {
            return recipient.amount;
        });
        const total = walletManager.amountsSumFromStrings(amounts);
        return Utils.removeTrailingZeros(walletManager.displayAmount(total));
    }

    // called on "transfer"
    function handlePayment(recipients, paymentId, mixinCount, priority, description, createFile) {
        if (dexAutoTx) {
            appWindow.showStatusMessage(qsTr("The wallet is sending mined XMZ to your trading wallet; try again in a few seconds."), 4)
            return
        }
        console.log("Creating transaction: ")
        console.log("\trecipients: ", recipients,
                    ", payment_id: ", paymentId,
                    ", mixins: ", mixinCount,
                    ", priority: ", priority,
                    ", description: ", description);

        const recipientAll = recipients.find(function (recipient) {
            return recipient.amount == "(all)";
        });
        if (recipientAll && recipients.length > 1) {
            throw "Sending all requires one destination address";
        }

        txConfirmationPopup.bottomTextAnimation.running = false;
        txConfirmationPopup.bottomText.text  = qsTr("Creating transaction...") + translationManager.emptyString;
        txConfirmationPopup.recipients = recipients;
        txConfirmationPopup.transactionAmount = recipientAll ? "(all)" : getDisplayAmountTotal(recipients);
        txConfirmationPopup.transactionPriority = priority;
        txConfirmationPopup.transactionDescription = description;
        txConfirmationPopup.open();

        if (recipientAll) {
            currentWallet.createTransactionAllAsync(recipientAll.address, paymentId, mixinCount, priority);
        } else {
            const addresses = recipients.map(function (recipient) {
                return recipient.address;
            });
            const amountsxmr = recipients.map(function (recipient) {
                return recipient.amount;
            });
            currentWallet.createTransactionAsync(addresses, paymentId, amountsxmr, mixinCount, priority);
        }
    }

    //Choose where to save transaction
    FileDialog {
        id: saveTxDialog
        title: "Please choose a location"
        folder: "file://" + appWindow.accountsDir
        selectExisting: false;

        onAccepted: {
            handleTransactionConfirmed()
        }
        onRejected: {
            // do nothing

        }

    }


    function handleSweepUnmixable() {
        console.log("Creating transaction: ")

        txConfirmationPopup.sweepUnmixable = true;
        transaction = currentWallet.createSweepUnmixableTransaction();
        if (transaction.status !== PendingTransaction.Status_Ok) {
            console.error("Can't create transaction: ", transaction.errorString);
            txConfirmationPopup.errorText.text  = qsTr("Can't create transaction: ") + transaction.errorString + translationManager.emptyString
            // deleting transaction object, we don't want memleaks
            currentWallet.disposeTransaction(transaction);

        } else if (transaction.txCount == 0) {
            console.error("No unmixable outputs to sweep");
            txConfirmationPopup.errorText.text  = qsTr("No unmixable outputs to sweep") + translationManager.emptyString
            // deleting transaction object, we don't want memleaks
            currentWallet.disposeTransaction(transaction);
        } else {
            console.log("Transaction created, amount: " + walletManager.displayAmount(transaction.amount)
                    + ", fee: " + walletManager.displayAmount(transaction.fee));
            txConfirmationPopup.transactionAmount = Utils.removeTrailingZeros(walletManager.displayAmount(transaction.amount));
            txConfirmationPopup.transactionFee = Utils.removeTrailingZeros(walletManager.displayAmount(transaction.fee));
            // committing transaction
        }
        txConfirmationPopup.open();
    }

    // called after user confirms transaction
    function handleTransactionConfirmed(fileName) {
        // View only wallet - we save the tx
        if(viewOnly){
            // No file specified - abort
            if(!saveTxDialog.fileUrl) {
                currentWallet.disposeTransaction(transaction)
                return;
            }

            var path = walletManager.urlToLocalPath(saveTxDialog.fileUrl)

            // Store to file
            transaction.setFilename(path);
        }
        appWindow.showProcessingSplash(qsTr("Sending transaction ..."));
        currentWallet.commitTransactionAsync(transaction);
    }

    function onTransactionCommitted(success, transaction, txid) {
        if (dexAutoTx && dexAutoTx.stage === "committing" && transaction === dexAutoTx.pt) {
            var err = success ? "" : transaction.errorString
            currentWallet.refresh()
            currentWallet.disposeTransaction(transaction)
            currentWallet.storeAsync(function(ok) {})
            dexAutoFinish(success, txid, err)
            return
        }
        hideProcessingSplash();
        if (!success) {
            console.log("Error committing transaction: " + transaction.errorString);
            informationPopup.title = qsTr("Error") + translationManager.emptyString
            informationPopup.text  = qsTr("Couldn't send the money: ") + transaction.errorString
            informationPopup.icon  = StandardIcon.Critical
            informationPopup.onCloseCallback = null;
            informationPopup.open();
        } else {
            if (txConfirmationPopup.transactionDescription.length > 0) {
                for (var i = 0; i < txid.length; ++i)
                    currentWallet.setUserNote(txid[i], txConfirmationPopup.transactionDescription);
            }

            // Clear tx fields
            middlePanel.transferView.clearFields()
            txConfirmationPopup.clearFields()
            successfulTxPopup.open(txid)
        }
        currentWallet.refresh()
        currentWallet.disposeTransaction(transaction)
        currentWallet.storeAsync(function(success) {
            if (!success) {
                appWindow.showStatusMessage(qsTr("Failed to store the wallet"), 3);
            }
        });
    }

    function doSearchInHistory(searchTerm) {
        middlePanel.searchInHistory(searchTerm);
        leftPanel.selectItem(middlePanel.state)
    }

    // called on "getProof"
    function handleGetProof(txid, address, message, amount) {
        if (amount !== null && amount.length > 0) {
            var result = currentWallet.getReserveProof(false, currentWallet.currentSubaddressAccount, amount, message)
            txProofComputed(null, result)
        } else {
            console.log("Getting payment proof: ")
            console.log("\ttxid: ", txid,
                        ", address: ", address,
                        ", message: ", message);
            function spendProofFallback(txid, result){
                if (!result || result.indexOf("error|") === 0) {
                    currentWallet.getSpendProofAsync(txid, message, txProofComputed);
                } else {
                    txProofComputed(txid, result);
                }
            }
            if (address.length > 0)
                currentWallet.getTxProofAsync(txid, address, message, spendProofFallback);
            else
                spendProofFallback(txid, null);
        }
        informationPopup.open()
    }

    function txProofComputed(txid, result){
        if (result.indexOf("error|") === 0) {
            var errorString = result.split("|")[1];
            informationPopup.text = qsTr("Couldn't generate a proof because of the following reason: \n") + errorString + translationManager.emptyString;
            informationPopup.icon = StandardIcon.Critical;
        } else {
            informationPopup.text  = result;
            informationPopup.icon = StandardIcon.Critical;
        }
    }

    // called on "checkProof"
    function handleCheckProof(txid, address, message, signature) {
        console.log("Checking payment proof: ")
        console.log("\ttxid: ", txid,
                    ", address: ", address,
                    ", message: ", message,
                    ", signature: ", signature);

        var result;
        var isReserveProof = signature.indexOf("ReserveProofV") === 0;
        if (address.length > 0 && !isReserveProof) {
            result = currentWallet.checkTxProof(txid, address, message, signature);
        } 
        else if (isReserveProof) {
            result = currentWallet.checkReserveProof(address, message, signature);
        } 
        else {
            result = currentWallet.checkSpendProof(txid, message, signature);
        }
        var results = result.split("|");
        if (address.length > 0 && results.length == 5 && results[0] === "true" && !isReserveProof) {
            var good = results[1] === "true";
            var received = results[2];
            var in_pool = results[3] === "true";
            var confirmations = results[4];

            informationPopup.title  = qsTr("Payment proof check") + translationManager.emptyString;
            informationPopup.icon = StandardIcon.Information
            if (!good) {
                informationPopup.text = qsTr("Bad signature");
                informationPopup.icon = StandardIcon.Critical;
            } else if (received > 0) {
                if (in_pool) {
                    informationPopup.text = qsTr("This address received %1 XMZ, but the transaction is not yet mined").arg(walletManager.displayAmount(received));
                }
                else {
                    informationPopup.text = qsTr("This address received %1 XMZ, with %2 confirmation(s).").arg(walletManager.displayAmount(received)).arg(confirmations);
                }
            }
            else {
                informationPopup.text = qsTr("This address received nothing");
            }
        }
        else if (results.length == 2 && results[0] === "true") {
            var good = results[1] === "true";
            informationPopup.title = qsTr("Payment proof check") + translationManager.emptyString;
            informationPopup.icon = good ? StandardIcon.Information : StandardIcon.Critical;
            informationPopup.text = good ? qsTr("Good signature") : qsTr("Bad signature");
        } 
        else if (isReserveProof && results[0] === "true") {
            var good = results[1] === "true";
            informationPopup.title = qsTr("Reserve proof check") + translationManager.emptyString;
            informationPopup.icon = good ? StandardIcon.Information : StandardIcon.Critical;
            informationPopup.text = good ? qsTr("Good signature on %1 total and %2 spent.").arg(results[2]).arg(results[3]) : qsTr("Bad signature");
        }
        else {
            informationPopup.title  = qsTr("Error") + translationManager.emptyString;
            informationPopup.text = currentWallet.errorString;
            informationPopup.icon = StandardIcon.Critical
        }
        informationPopup.onCloseCallback = null
        informationPopup.open()
    }

    function showProcessingSplash(message) {
        console.log("Displaying processing splash")
        if (typeof message != 'undefined') {
            splash.messageText = message
        }

        leftPanel.enabled = false;
        middlePanel.enabled = false;
        titleBar.enabled = false;
        splash.show();
    }

    function hideProcessingSplash() {
        console.log("Hiding processing splash")
        splash.close();

        if (!passwordDialog.visible) {
            leftPanel.enabled = true
            middlePanel.enabled = true
            titleBar.enabled = true
        }
    }

    // close wallet and show wizard
    function showWizard(){
        walletInitialized = false;
        closeWallet(function() {
            wizard.restart();
            wizard.wizardState = "wizardHome";
            rootItem.state = "wizard"
            // reset balance, clear spendable funds message
            clearMonzeroCardLabelText();
            leftPanel.minutesToUnlock = "";
            // reset fields
            middlePanel.addressBookView.clearFields();
            middlePanel.transferView.clearFields();
            middlePanel.receiveView.clearFields();
            middlePanel.historyView.clearFields();
            middlePanel.advancedView.clearFields();
            // disable timers
            userInActivityTimer.running = false;
        });
    }

    objectName: "appWindow"
    visible: true
    width: screenAvailableWidth > 980
        ? 980
        : Math.min(screenAvailableWidth, 800)
    height: screenAvailableHeight > maxWindowHeight
        ? maxWindowHeight
        : Math.min(screenAvailableHeight, 700)
    color: MonzeroComponents.Style.appWindowBackgroundColor
    flags: persistentSettings.customDecorations ? Windows.flagsCustomDecorations : Windows.flags

    Timer {
        id: fiatPriceTimer
        interval: 1000 * 60;
        running: persistentSettings.fiatPriceEnabled && currentWallet !== undefined
        repeat: true
        onTriggered: appWindow.fiatApiRefresh()
        triggeredOnStart: true
    }

    function fiatApiParseTicker(url, resp, currency){
        // parse & validate incoming JSON
        if(url === appWindow.fiatPriceAPIs["monzero"]["xmrusd"]){
            var r = Utils.xmzPriceFromMarkets(resp);
            if (r.error) {
                appWindow.fiatApiError("monzero.org price: " + r.error);
                return 0;
            }
            return r.price;
        }
        return 0;
    }

    function fiatApiGetCurrency(url) {
        var apis = appWindow.fiatPriceAPIs;
        for (var api in apis){
            if (!apis.hasOwnProperty(api))
               continue;

            for (var cur in apis[api]){
                if(!apis[api].hasOwnProperty(cur))
                    continue;

                if (apis[api][cur] === url) {
                    return cur;
                }
            }
        }
    }

    function fiatApiJsonReceived(url, resp, error) {
        // Any failure clears the price, so an old or wrong value is never shown as current
        if (error) {
            appWindow.fiatApiError(error);
            appWindow.fiatApiClearPrice();
            return;
        }

        try {
            resp = JSON.parse(resp);
        } catch (e) {
            appWindow.fiatApiError("bad JSON: " + e);
            appWindow.fiatApiClearPrice();
            return;
        }

        // handle incoming JSON, set ticker
        var currency = appWindow.fiatApiGetCurrency(url);
        if(typeof currency == "undefined"){
            appWindow.fiatApiError("could not get currency");
            appWindow.fiatApiClearPrice();
            return;
        }

        var ticker = appWindow.fiatApiParseTicker(url, resp, currency);
        if(!(ticker > 0)){
            appWindow.fiatApiError("could not get ticker");
            appWindow.fiatApiClearPrice();
            return;
        }

        appWindow.fiatPrice = ticker;

        appWindow.updateBalance();
    }

    function fiatApiRefresh(){
        // trigger API call
        if(!persistentSettings.fiatPriceEnabled)
            return;

        // Settings saved by older versions may name a removed source (kraken, coingecko,
        // cryptocompare) or EUR: move them to the one source and USD.
        if(!appWindow.fiatPriceAPIs.hasOwnProperty(persistentSettings.fiatPriceProvider))
            persistentSettings.fiatPriceProvider = appWindow.fiatPriceDefaultProvider;
        var provider = appWindow.fiatPriceAPIs[persistentSettings.fiatPriceProvider];
        if(!provider.hasOwnProperty(persistentSettings.fiatPriceCurrency))
            persistentSettings.fiatPriceCurrency = "xmrusd";
        var userCurrency = persistentSettings.fiatPriceCurrency;

        var url = provider[userCurrency];
        network.getJSON(url, fiatApiJsonReceived);
    }

    function fiatApiCurrencySymbol() {
        switch (persistentSettings.fiatPriceCurrency) {
            case "xmrusd":
                return "USD";
            default:
                console.error("unsupported currency", persistentSettings.fiatPriceCurrency);
                return "UNSUPPORTED";
        }
    }

    function fiatApiConvertToFiat(amount) {
        const ticker = appWindow.fiatPrice;
        if(ticker <= 0){
            fiatApiError("Invalid ticker value: " + ticker);
            return "?.??";
        }
        return (amount * ticker).toFixed(2);
    }

    function fiatApiConvertToXMZ(amount) {
        const ticker = appWindow.fiatPrice;
        if(ticker <= 0){
            fiatApiError("Invalid ticker value: " + ticker);
            return "?.??";
        }
        // 11 decimals: XMZ has 11, and the wallet cannot parse a 12th
        return Utils.xmzForFiat(amount, ticker) || "?.??";
    }

    function fiatApiClearPrice() {
        if (appWindow.fiatPrice !== 0) {
            appWindow.fiatPrice = 0;
            if (currentWallet)
                appWindow.updateBalance();
        }
    }

    function fiatApiUpdateBalance(balance){
        // update balance card
        var bFiat = "?.??"
        if (!hideBalanceForced && !persistentSettings.hideBalance) {
            bFiat = fiatApiConvertToFiat(balance);
        }
        leftPanel.balanceFiatString = bFiat;
    }

    function fiatApiError(msg){
        console.log("fiatPriceError: " + msg);
    }

    function dexSendOwnWallets() {
        if (typeof dexEngine === "undefined" || !dexEngine || typeof dexEngine.setOwnWallets !== "function") return
        var m = {}
        try { m = JSON.parse(persistentSettings.dexExternalWallets || "{}") || {} } catch (e) { m = {} }
        dexEngine.setOwnWallets(m)
    }

    Component.onCompleted: {
        dexSendOwnWallets()
        // Before the trading wallets start (they start once the event loop runs)
        dexFollowXmzNode(persistentSettings.useRemoteNode ? remoteNodesModel.currentRemoteNode().address : localDaemonAddress)
        if (typeof dexEngine !== "undefined" && dexEngine && typeof dexEngine.setAutoApproveEvmTrades === "function") dexEngine.setAutoApproveEvmTrades(persistentSettings.dexAutoApprove)
        if (screenAvailableWidth > width) {
            x = (screenAvailableWidth - width) / 2;
        }
        if (screenAvailableHeight > height) {
            y = (screenAvailableHeight - height) / 2;
        }

        translationManager.setLanguage(persistentSettings.locale.split("_")[0]);

        applyWalletMode(persistentSettings.walletMode);

        //
        walletManager.walletOpened.connect(onWalletOpened);
        walletManager.deviceButtonRequest.connect(onDeviceButtonRequest);
        walletManager.deviceButtonPressed.connect(onDeviceButtonPressed);
        walletManager.checkUpdatesComplete.connect(onWalletCheckUpdatesComplete);
        walletManager.walletPassphraseNeeded.connect(onWalletPassphraseNeededManager);
        IPC.uriHandler.connect(onUriHandler);

        if(typeof daemonManager != "undefined") {
            daemonManager.daemonStarted.connect(onDaemonStarted);
            daemonManager.daemonStartFailure.connect(onDaemonStartFailure);
            daemonManager.daemonStopped.connect(onDaemonStopped);
        }

        // Connect app exit to qml window exit handling
        mainApp.closing.connect(appWindow.close);

        if( appWindow.qrScannerEnabled ){
            console.log("qrScannerEnabled : load component QRCodeScanner");
            var component = Qt.createComponent("components/QRCodeScanner.qml");
            if (component.status == Component.Ready) {
                console.log("Camera component ready");
                cameraUi = component.createObject(appWindow);
            } else {
                console.log("component not READY !!!");
                appWindow.qrScannerEnabled = false;
            }
        } else console.log("qrScannerEnabled disabled");

        if(!walletsFound()) {
            wizard.wizardState = "wizardLanguage";
            rootItem.state = "wizard"
        } else {
            wizard.wizardState = "wizardHome";
            rootItem.state = "normal"
            logger.resetLogFilePath(persistentSettings.portable);
            openWallet("wizard");
        }

        const desktopEntryEnabled = (typeof builtWithDesktopEntry != "undefined") && builtWithDesktopEntry;
        if (persistentSettings.askDesktopShortcut && !persistentSettings.portable && desktopEntryEnabled) {
            persistentSettings.askDesktopShortcut = false;

            if (isTails) {
                oshelper.createDesktopEntry();
            } else if (isLinux) {
                confirmationDialog.title = qsTr("Desktop entry") + translationManager.emptyString;
                confirmationDialog.text  = qsTr("Would you like to register Monzero GUI Desktop entry?") + translationManager.emptyString;
                confirmationDialog.icon = StandardIcon.Question;
                confirmationDialog.cancelText = qsTr("No") + translationManager.emptyString;
                confirmationDialog.okText = qsTr("Yes") + translationManager.emptyString;
                confirmationDialog.onAcceptedCallback = function() {
                    oshelper.createDesktopEntry();
                };
                confirmationDialog.onRejectedCallback = null;
                confirmationDialog.open();
            }
        }

        remoteNodesModel.initialize();
        // A ready remote node, so "Connect to a remote node" works without typing an address
        if (remoteNodesModel.count === 0 && monzeroPublicNode() !== "") {
            remoteNodesModel.append({address: monzeroPublicNode(), username: "", password: "", trusted: false});
            remoteNodesModel.store();
        }
    }

    MonzeroSettings {
        id: persistentSettings
        fileName: {
            if(isTails && tailsUsePersistence)
                return homePath + "/Persistent/Monzero/monero-core.conf";
            return "";
        }

        property bool askDesktopShortcut: isLinux
        property bool askStopLocalNode: true
        property string language: 'English (US)'
        property string language_wallet: 'English'
        property string locale: 'en_US'
        property string account_name
        property string wallet_path
        property bool   allow_background_mining : false
        property bool   allow_p2pool_mining : false
        property bool   allowRemoteNodeMining : false
        property bool   miningIgnoreBattery : true
        property int    miningModeSelected: 0
        property int    chainDropdownSelected: 0
        property var    nettype: NetworkType.MAINNET
        property int    restore_height : 0
        property bool   is_trusted_daemon : false  // TODO: drop after v0.17.2.0 release
        property bool   is_recovering : false
        property bool   is_recovering_from_device : false
        property bool   customDecorations : true
        property string daemonFlags
        property string p2poolFlags
        property int logLevel: 0
        property string logCategories: ""
        property string daemonUsername: "" // TODO: drop after v0.17.2.0 release
        property string daemonPassword: "" // TODO: drop after v0.17.2.0 release
        property bool transferShowAdvanced: false
        property bool receiveShowAdvanced: false
        property bool historyShowAdvanced: false
        property bool historyHumanDates: true
        property string blockchainDataDir: ""
        property bool useRemoteNode: isAndroid
        property string remoteNodeAddress: "" // TODO: drop after v0.17.2.0 release
        property string remoteNodesSerialized: JSON.stringify({
                selected: 0,
                nodes: remoteNodeAddress != ""
                    ? [{
                        address: remoteNodeAddress,
                        username: daemonUsername,
                        password: daemonPassword,
                        trusted: is_trusted_daemon,
                    }]
                    : [],
            })
        property string bootstrapNodeAddress: ""
        // DEX: the user's own EVM wallet (e.g. MetaMask) that funds BNB trades and receives payouts. Optional.
        property string dexExternalWallet: ""
        // DEX: the user's own wallets per coin, as JSON {"BTC": "bc1…", "LTC": "ltc1…", …}. Optional.
        property string dexExternalWallets: "{}"
        // The engine pays finished trades out to these by itself (before the DEX page's account)
        onDexExternalWalletsChanged: appWindow.dexSendOwnWallets()
        // DEX: the Monzero Wallet app's wallet each network trades from, by name: {"ETH": "eth1", …}
        property string dexTradeFrom: "{}"
        // DEX: approve each trade as soon as its terms are agreed (no click per trade)
        property bool dexAutoApprove: true
        // DEX: the simple Swap screen first (the order book and limit orders under "Advanced")
        property bool dexSimpleSwap: true
        // DEX: XMZ bought on the DEX goes on to the main wallet by itself once it is spendable
        property bool dexAutoHome: true
        // DEX: sell mined XMZ automatically (off until the user turns it on; see DexAutoSell.qml)
        property bool dexAutoSell: false
        property string dexAutoSellCoin: "SOL"
        property int dexAutoSellPercent: 100
        property string dexAutoSellMinUsd: ""
        property int dexAutoSellBatch: 500
        property bool dexAutoSellPool: true
        property int dexAutoSellSince: 0
        property string dexAutoSellState: "{}"
        onDexAutoApproveChanged: if (typeof dexEngine !== "undefined" && dexEngine && typeof dexEngine.setAutoApproveEvmTrades === "function") dexEngine.setAutoApproveEvmTrades(dexAutoApprove)
        property bool segregatePreForkOutputs: true
        property bool keyReuseMitigation2: true
        property int segregationHeight: 0
        property int kdfRounds: 1
        property bool displayWalletNameInTitleBar: true
        property bool hideBalance: false
        property bool askPasswordBeforeSending: true
        property bool lockOnUserInActivity: true
        property int walletMode: 2
        property int lockOnUserInActivityInterval: 10  // minutes
        property bool blackTheme: MonzeroComponents.Style.blackTheme
        // The user's own colours and wallet-card picture (JSON; see Style.custom)
        property string customTheme: "{}"
        property bool checkForUpdates: true
        property bool autosave: true
        property int autosaveMinutes: 10
        property bool pruneBlockchain: false

        property bool fiatPriceEnabled: false
        property bool fiatPriceToggle: false
        property string fiatPriceProvider: "monzero"
        property string fiatPriceCurrency: "xmrusd"

        property string proxyAddress: "127.0.0.1:9050"
        property bool proxyEnabled: isTails
        function getProxyAddress() {
            if ((socksProxyFlagSet && socksProxyFlag == "") || !proxyEnabled) {
                return "";
            }
            var proxyAddressSetOrForced = socksProxyFlagSet ? socksProxyFlag : proxyAddress;
            if (proxyAddressSetOrForced == "") {
                return "127.0.0.1:0";
            }
            return proxyAddressSetOrForced;
        }
        function getWalletProxyAddress() {
            if (!useRemoteNode) {
                return "";
            } else {
                const remoteAddress = remoteNodesModel.currentRemoteNode().address;
                // skip proxy when using localhost remote node
                if (remoteAddress.startsWith("127.0.0.1:") || remoteAddress.startsWith("localhost:")) {
                    return "";
                } else {
                    return getProxyAddress();
                }
            }
        }

        Component.onCompleted: {
            MonzeroComponents.Style.blackTheme = persistentSettings.blackTheme
            try { MonzeroComponents.Style.custom = JSON.parse(persistentSettings.customTheme || "{}") || {} } catch (e) { MonzeroComponents.Style.custom = {} }
        }
    }

    ListModel {
        id: remoteNodesModel

        property int selected: 0

        signal store()

        function initialize() {
            try {
                const remoteNodes = JSON.parse(persistentSettings.remoteNodesSerialized);
                for (var index = 0; index < remoteNodes.nodes.length; ++index) {
                    const remoteNode = remoteNodes.nodes[index];
                    remoteNodesModel.append(remoteNode);
                }
                selected = remoteNodes.selected % remoteNodesModel.count || 0;
            } catch (e) {
                console.error('failed to parse remoteNodesSerialized', e);
            }

            store.connect(function() {
                var remoteNodes = [];
                for (var index = 0; index < remoteNodesModel.count; ++index) {
                    remoteNodes.push(remoteNodesModel.get(index));
                }
                persistentSettings.remoteNodesSerialized = JSON.stringify({
                    selected: selected,
                    nodes: remoteNodes
                });
            });
        }

        function appendIfNotExists(newRemoteNode) {
            for (var index = 0; index < remoteNodesModel.count; ++index) {
                const remoteNode = remoteNodesModel.get(index);
                if (remoteNode.address == newRemoteNode.address &&
                    remoteNode.username == newRemoteNode.username &&
                    remoteNode.password == newRemoteNode.password &&
                    remoteNode.trusted == newRemoteNode.trusted) {
                        return index;
                }
            }
            remoteNodesModel.append(newRemoteNode);
            return remoteNodesModel.count - 1;
        }

        function applyRemoteNode(index) {
            selected = index;
            const remoteNode = currentRemoteNode();
            persistentSettings.useRemoteNode = true;
            if (currentWallet) {
                currentWallet.setDaemonLogin(remoteNode.username, remoteNode.password);
                currentWallet.setTrustedDaemon(remoteNode.trusted);
                appWindow.connectRemoteNode();
            }
        }

        function currentRemoteNode() {
            if (selected < remoteNodesModel.count) {
                return remoteNodesModel.get(selected);
            }
            return {
                address: "",
                username: "",
                password: "",
                trusted: false,
            };
        }

        function removeSelectNextIfNeeded(index) {
            remoteNodesModel.remove(index);
            if (selected == index) {
                applyRemoteNode(selected % remoteNodesModel.count || 0);
            } else if (selected > index) {
                selected = selected - 1;
            }
        }

        onCountChanged: store()
        onDataChanged: store()
        onSelectedChanged: store()
    }

    // Information dialog
    // Sells mined XMZ on the DEX when the user turned it on (Exchange, "Sell what I mine")
    MonzeroComponents.DexAutoSell {
        id: dexAutoSell
        dex: typeof dexEngine !== "undefined" ? dexEngine : null
        settings: persistentSettings
    }

    MonzeroComponents.DexWebPrompt {
        // The DEX web page's connection request and trade approvals, whatever page is open
        z: parent.z + 2
        dex: typeof dexEngine !== "undefined" ? dexEngine : null
        web: typeof dexWeb !== "undefined" ? dexWeb : null
    }

    StandardDialog {
        // dynamically change onclose handler
        property var onCloseCallback
        id: informationPopup
        anchors.fill: parent
        z: parent.z + 1
        cancelVisible: false
        onAccepted:  {
            if (onCloseCallback) {
                onCloseCallback()
            }
        }
    }

    // Transaction confirmation popup
    TxConfirmationDialog {
        // dynamically change onclose handler
        id: txConfirmationPopup
        z: parent.z + 1
        onAccepted: {
            var handleAccepted = function() {
                // Save transaction to file if view only wallet
                if (viewOnly) {
                    saveTxDialog.open();
                } else {
                    handleTransactionConfirmed()
                }
            }
            close();
            passwordDialog.onAcceptedCallback = function() {
                if(walletPassword === passwordDialog.password){
                    handleAccepted()
                } else {
                    passwordDialog.showError(qsTr("Wrong password") + translationManager.emptyString);
                }
            }
            passwordDialog.onRejectedCallback = null;
            if(!persistentSettings.askPasswordBeforeSending) {
                handleAccepted()
            } else {
                passwordDialog.open(
                    "",
                    "",
                    (appWindow.viewOnly ? qsTr("Save transaction file") : qsTr("Send transaction")) + translationManager.emptyString,
                    appWindow.viewOnly ? "" : FontAwesome.arrowCircleRight);
            }
        }
    }

    // Transaction successfully sent popup
    SuccessfulTxDialog {
        id: successfulTxPopup
        z: parent.z + 1
    }

    StandardDialog {
        z: parent.z + 1
        id: confirmationDialog
        anchors.fill: parent
        property var onAcceptedCallback
        property var onRejectedCallback
        onAccepted:  {
            if (onAcceptedCallback)
                onAcceptedCallback()
        }
        onRejected: {
            if (onRejectedCallback)
                onRejectedCallback();
        }
    }

    MonzeroComponents.UpdateDialog {
        id: updateDialog

        allowed: !passwordDialog.visible && !inputDialog.visible && !splash.visible && !devicePassphraseDialog.visible
        x: (parent.width - width) / 2
        y: (parent.height - height) / 2
    }

    MonzeroComponents.RemoteNodeDialog {
        id: remoteNodeDialog
    }

    // Choose blockchain folder
    FileDialog {
        id: blockchainFileDialog
        property string directory: ""
        signal changed();

        title: "Please choose a folder"
        selectFolder: true
        folder: "file://" + persistentSettings.blockchainDataDir

        onRejected: console.log("data dir selection canceled")
        onAccepted: {
            var dataDir = walletManager.urlToLocalPath(blockchainFileDialog.fileUrl)
            var validator = daemonManager.validateDataDir(dataDir, estimatedBlockchainSize);
            if(validator.valid) {
                persistentSettings.blockchainDataDir = dataDir;
            } else {
                confirmationDialog.title = qsTr("Warning") + translationManager.emptyString;
                confirmationDialog.text = "";
                if(validator.readOnly)
                    confirmationDialog.text  += qsTr("Error: Filesystem is read only") + "\n\n"
                if(validator.storageAvailable < estimatedBlockchainSize)
                    confirmationDialog.text  += qsTr("Warning: There's only %1 GB available on the device. Blockchain requires ~%2 GB of data.").arg(validator.storageAvailable).arg(estimatedBlockchainSize) + "\n\n"
                else
                    confirmationDialog.text  += qsTr("Note: There's %1 GB available on the device. Blockchain requires ~%2 GB of data.").arg(validator.storageAvailable).arg(estimatedBlockchainSize) + "\n\n"
                if(validator.unsupportedPath)
                    confirmationDialog.text  += qsTr("Error: the node cannot use a folder whose path has letters outside A-Z (such as é, ö or non-Latin letters). Choose a folder like C:\\MonzeroData.") + "\n\n"
                if(!validator.lmdbExists)
                    confirmationDialog.text  += qsTr("Note: lmdb folder not found. A new folder will be created.") + "\n\n"

                confirmationDialog.icon = StandardIcon.Question

                // Continue
                confirmationDialog.onAcceptedCallback = function() {
                    if (!validator.unsupportedPath)
                        persistentSettings.blockchainDataDir = dataDir
                }

                // Cancel
                confirmationDialog.onRejectedCallback = function() { };
                confirmationDialog.open()
            }

            blockchainFileDialog.directory = blockchainFileDialog.fileUrl;
            delete validator;
        }
    }

    PasswordDialog {
        id: passwordDialog
        visible: false
        z: parent.z + 2
        anchors.fill: parent
        property var onAcceptedCallback
        property var onRejectedCallback
        onAccepted: {
            if (onAcceptedCallback)
                onAcceptedCallback();
        }
        onRejected: {
            if (onRejectedCallback)
                onRejectedCallback();
        }
        onAcceptedNewPassword: {
            if (currentWallet.setPassword(passwordDialog.password)) {
                appWindow.walletPassword = passwordDialog.password;
                informationPopup.title = qsTr("Information") + translationManager.emptyString;
                informationPopup.text  = qsTr("Password changed successfully") + translationManager.emptyString;
                informationPopup.icon  = StandardIcon.Information;
            } else {
                informationPopup.title  = qsTr("Error") + translationManager.emptyString;
                informationPopup.text  = qsTr("Error: ") + currentWallet.errorString;
                informationPopup.icon  = StandardIcon.Critical;
            }
            informationPopup.onCloseCallback = null;
            informationPopup.open();
        }
        onRejectedNewPassword: {}
        Keys.enabled: !passwordDialog.visible && informationPopup.visible
        Keys.onEnterPressed: informationPopup.close()
        Keys.onReturnPressed: informationPopup.close()
    }

    DevicePassphraseDialog {
        id: devicePassphraseDialog
        visible: false
        z: parent.z + 1
        anchors.fill: parent
    }

    InputDialog {
        id: inputDialog
        visible: false
        z: parent.z + 1
        anchors.fill: parent
        property var onAcceptedCallback
        property var onRejectedCallback
        onAccepted:  {
            if (onAcceptedCallback)
                onAcceptedCallback()
        }
        onRejected:  {
            if (onRejectedCallback)
                onRejectedCallback()
        }
    }

    DaemonManagerDialog {
        id: daemonManagerDialog
        onRejected: {
            middlePanel.settingsView.settingsStateViewState = "Node";
            loadPage("Settings");
        }

    }

    ProcessingSplash {
        id: splash
        width: appWindow.width / 2
        height: appWindow.height / 2.66
        x: (appWindow.width - width) / 2
        y: (appWindow.height - height) / 2
        messageText: qsTr("Please wait...") + translationManager.emptyString
    }

    Item {
        id: rootItem
        anchors.fill: parent
        clip: true

        state: "wizard"
        states: [
            State {
                name: "wizard"
                PropertyChanges { target: middlePanel; visible: false }
                PropertyChanges { target: wizard; visible: true }
                PropertyChanges { target: resizeArea; visible: true }
                PropertyChanges { target: titleBar; state: "essentials" }
            }, State {
                name: "normal"
                PropertyChanges { target: middlePanel; visible: true }
                PropertyChanges { target: wizard; visible: false }
                PropertyChanges { target: resizeArea; visible: true }
                PropertyChanges { target: titleBar; state: "default" }
            }
        ]

        Item {
            id: blurredArea
            anchors.fill: parent

            LeftPanel {
                id: leftPanel
                anchors.top: parent.top
                anchors.left: parent.left
                anchors.bottom: parent.bottom
                visible: rootItem.state == "normal" && middlePanel.state != "Merchant"
                currentAccountIndex: currentWallet ? currentWallet.currentSubaddressAccount : 0
                currentAccountLabel: {
                    if (currentWallet) {
                        return currentWallet.getSubaddressLabel(currentWallet.currentSubaddressAccount, 0);
                    }
                    return qsTr("Primary account") + translationManager.emptyString;
                }

                onTransferClicked: {
                    middlePanel.state = "Transfer";
                    middlePanel.flickable.contentY = 0;
                    updateBalance();
                }

                onReceiveClicked: {
                    middlePanel.state = "Receive";
                    middlePanel.flickable.contentY = 0;
                    updateBalance();
                }

                onHistoryClicked: {
                    middlePanel.state = "History";
                    middlePanel.flickable.contentY = 0;
                    updateBalance();
                }

                onAddressBookClicked: {
                    middlePanel.state = "AddressBook";
                    middlePanel.flickable.contentY = 0;
                    updateBalance();
                }

                onAdvancedClicked: {
                    middlePanel.state = "Advanced";
                    middlePanel.flickable.contentY = 0;
                    updateBalance();
                }

                onSettingsClicked: {
                    middlePanel.state = "Settings";
                    middlePanel.flickable.contentY = 0;
                    updateBalance();
                }

                onAccountClicked: {
                    middlePanel.state = "Account";
                    middlePanel.flickable.contentY = 0;
                    updateBalance();
                }

                onAssetsClicked: {
                    middlePanel.state = "Assets";
                    middlePanel.flickable.contentY = 0;
                    updateBalance();
                }

                onWalletsClicked: {
                    middlePanel.state = "Wallets";
                    middlePanel.flickable.contentY = 0;
                }

                onDexClicked: {
                    if (!dexPrototypeEnabled) return;
                    middlePanel.state = "Dex";
                    middlePanel.flickable.contentY = 0;
                    updateBalance();
                }
            }

            MiddlePanel {
                id: middlePanel
                accountView.currentAccountIndex: currentWallet ? currentWallet.currentSubaddressAccount : 0
                anchors.top: parent.top
                anchors.bottom: parent.bottom
                anchors.left: leftPanel.visible ? leftPanel.right : parent.left
                anchors.right: parent.right
                state: "Transfer"
            }

            WizardController {
                id: wizard
                anchors.fill: parent
                onUseMonzeroClicked: {
                    rootItem.state = "normal";
                    appWindow.openWallet("wizard");
                }
            }
        }

        FastBlur {
            id: blur
            anchors.fill: blurredArea
            source: blurredArea
            radius: 64
            visible: passwordDialog.visible || inputDialog.visible || splash.visible || updateDialog.visible ||
                devicePassphraseDialog.visible || txConfirmationPopup.visible || successfulTxPopup.visible ||
                remoteNodeDialog.visible
        }


        property int minWidth: 326
        property int minHeight: 400
        MouseArea {
            id: resizeArea
            enabled: persistentSettings.customDecorations
            hoverEnabled: true
            cursorShape: persistentSettings.customDecorations ? Qt.PointingHandCursor : Qt.ArrowCursor
            anchors.right: parent.right
            anchors.bottom: parent.bottom
            height: 34
            width: 34

            MonzeroEffects.ImageMask {
                anchors.centerIn: parent
                visible: persistentSettings.customDecorations
                image: "qrc:///images/resize.png"
                color: MonzeroComponents.Style.defaultFontColor
                width: 12
                height: 12
                opacity: (parent.containsMouse || parent.pressed) ? 0.5 : 1.0
            }

            property var previousPosition

            onPressed: {
                previousPosition = globalCursor.getPosition()
            }

            onPositionChanged: {
                if(!pressed) return
                var pos = globalCursor.getPosition()
                //var delta = previousPosition - pos
                var dx = previousPosition.x - pos.x
                var dy = previousPosition.y - pos.y

                if(appWindow.width - dx > parent.minWidth)
                    appWindow.width -= dx
                else appWindow.width = parent.minWidth

                if(appWindow.height - dy > parent.minHeight)
                    appWindow.height -= dy
                else appWindow.height = parent.minHeight
                previousPosition = pos
            }
        }

        TitleBar {
            id: titleBar
            visible: persistentSettings.customDecorations && middlePanel.state !== "Merchant"
            walletName: persistentSettings.displayWalletNameInTitleBar && rootItem.state != "wizard" ? appWindow.walletName : ""
            anchors.left: parent.left
            anchors.right: parent.right
            onCloseClicked: appWindow.close();
            onLockWalletClicked: appWindow.lock();
            onLanguageClicked: appWindow.toggleLanguageView();
            onCloseWalletClicked: appWindow.showWizard();
            onMaximizeClicked: appWindow.visibility = appWindow.visibility !== Window.Maximized ? Window.Maximized : Window.Windowed
            onMinimizeClicked: appWindow.visibility = Window.Minimized
        }

        MonzeroMerchant.MerchantTitlebar {
            id: titleBarOrange
            visible: persistentSettings.customDecorations && middlePanel.state === "Merchant"
            anchors.left: parent.left
            anchors.right: parent.right
            onCloseClicked: appWindow.close();
            onMaximizeClicked: appWindow.visibility = appWindow.visibility !== Window.Maximized ? Window.Maximized : Window.Windowed
            onMinimizeClicked: appWindow.visibility = Window.Minimized
        }

        // new ToolTip
        Rectangle {
            id: toolTip
            property alias text: content.text
            width: content.width + 12
            height: content.height + 17
            color: "#29BDB5"
            //radius: 3
            visible:false;

            Image {
                id: tip
                anchors.top: parent.bottom
                anchors.right: parent.right
                anchors.rightMargin: 5
                source: "qrc:///images/tip.png"
            }

            MonzeroComponents.TextPlain {
                id: content
                anchors.horizontalCenter: parent.horizontalCenter
                y: 6
                lineHeight: 0.7
                font.family: "Arial"
                font.pixelSize: 12
                color: "#FFFFFF"
            }
        }
    }

    function toggleLanguageView(){
        languageSidebar.visible ? languageSidebar.close() : languageSidebar.open();
        languageSidebar.selectCurrentLanguage()
        resetLanguageFields()
    }

    Timer {
        id: autosaveTimer
        interval: persistentSettings.autosaveMinutes * 60 * 1000
        repeat: true
        running: persistentSettings.autosave
        onTriggered: {
            if (currentWallet && !currentWallet.refreshing) {
                currentWallet.storeAsync(function(success) {
                    if (success) {
                        appWindow.showStatusMessage(qsTr("Autosaved the wallet"), 3);
                    } else {
                        appWindow.showStatusMessage(qsTr("Failed to autosave the wallet"), 3);
                    }
                });
            }
        }
    }

    // TODO: Make the callback dynamic
    Timer {
        id: statusMessageTimer
        interval: 5;
        running: false;
        repeat: false
        onTriggered: resetAndroidClose()
        triggeredOnStart: false
    }

    Timer {
        id: userInActivityTimer
        interval: 2000; running: false; repeat: true
        onTriggered: checkInUserActivity()
    }

    Timer {
        // enables theme transition animations after 500ms
        id: appThemeTransition
        running: true
        repeat: false
        interval: 500
        onTriggered: appWindow.themeTransition = true;
    }

    function checkNoSyncFlag() {
        if (!appWindow.daemonRunning) {
            return true;
        }
        if (appWindow.walletMode < 2 && daemonManager.noSync()) {
            return false;
        }
        return true;
    }

    function checkSimpleModeConnection(){
        const disconnectedTimeoutSec = 30;
        const firstCheckDelaySec = 2;

        const firstRun = appWindow.disconnectedEpoch == 0;
        if (firstRun) {
            appWindow.disconnectedEpoch = Utils.epoch() + firstCheckDelaySec - disconnectedTimeoutSec;
        } else if (!disconnected) {
            appWindow.disconnectedEpoch = Utils.epoch();
        }

        const sinceLastConnect = Utils.epoch() - appWindow.disconnectedEpoch;
        if (sinceLastConnect < disconnectedTimeoutSec && checkNoSyncFlag()) {
            return;
        }

        const simpleModeFlags = "--enable-dns-blocklist --out-peers 16 --no-igd";
        if (appWindow.daemonRunning) {
            appWindow.stopDaemon(function() {
                appWindow.startDaemon(simpleModeFlags)
            });
        } else {
            appWindow.startDaemon(simpleModeFlags);
        }
    }

    Timer {
        // Simple mode connection check timer
        id: simpleModeConnectionTimer
        interval: 2000
        running: appWindow.walletMode < 2 && currentWallet != undefined && daemonStartStopInProgress == 0
        repeat: true
        onTriggered: appWindow.checkSimpleModeConnection()
    }

    Rectangle {
        id: statusMessage
        z: 99
        visible: false
        property alias text: statusMessageText.text
        anchors.bottom: parent.bottom
        width: statusMessageText.contentWidth + 20
        anchors.horizontalCenter: parent.horizontalCenter
        color: MonzeroComponents.Style.blackTheme ? "black" : "white"
        height: 40
        MonzeroComponents.TextPlain {
            id: statusMessageText
            anchors.fill: parent
            anchors.margins: 10
            font.pixelSize: 14
            color: MonzeroComponents.Style.defaultFontColor
            themeTransition: false
        }
    }

    function resetAndroidClose() {
        console.log("resetting android close");
        androidCloseTapped = false;
        statusMessage.visible = false
    }

    function showStatusMessage(msg,timeout) {
        console.log("showing status message")
        statusMessageTimer.interval = timeout * 1000;
        statusMessageTimer.start()
        statusMessageText.text = msg;
        statusMessage.visible = true
    }

    function showDaemonIsRunningDialog(onClose) {
        // Show confirmation dialog
        confirmationDialog.title = qsTr("Local node is running") + translationManager.emptyString;
        confirmationDialog.text  = qsTr("Do you want to stop local node or keep it running in the background?") + translationManager.emptyString;
        confirmationDialog.icon = StandardIcon.Question;
        confirmationDialog.cancelText = qsTr("Force stop") + translationManager.emptyString;
        confirmationDialog.okText = qsTr("Keep it running") + translationManager.emptyString;
        confirmationDialog.onAcceptedCallback = function() {
            onClose();
        }
        confirmationDialog.onRejectedCallback = function() {
            stopDaemon(onClose);
        };
        confirmationDialog.open();
    }

    // Swaps still running when the wallet closes: they pause (coins stay safe), but a swap that runs
    // out of time is refunded only while the wallet is open. Ask once before closing.
    property bool dexCloseConfirmed: false
    function runningSwaps() {
        if (typeof dexEngine === "undefined" || !dexEngine || !dexEngine.evmTrades) return 0
        return dexEngine.evmTrades.filter(function (t) { return t.done !== true && t.approved === true }).length
    }
    // A swap that finished: say so wherever the user is in the wallet
    property var dexDoneSeen: ({})
    Connections {
        target: typeof dexEngine !== "undefined" ? dexEngine : null
        ignoreUnknownSignals: true
        function onEvmTradeChanged() {
            var seen = appWindow.dexDoneSeen, list = dexEngine.evmTrades || []
            for (var i = 0; i < list.length; ++i) {
                var t = list[i]
                if (t.done !== true || !t.tradeId || seen[t.tradeId]) continue
                seen[t.tradeId] = true
                if (t.approved !== true) continue
                appWindow.showStatusMessage(t.stage === "Done(Swapped)" ? qsTr("Swap finished: the coins are in your trading account.")
                                            : qsTr("A swap did not finish in time and was refunded."), 8)
            }
            appWindow.dexDoneSeen = seen
        }
    }

    // XMZ in the DEX trading wallet is not part of the main balance. After an update, a reinstall
    // into a new folder or a closed app, XMZ bought, refunded or kept for an offer can sit there
    // unnoticed ("my coins are gone"). Once per session, when the trading wallet is ready and holds
    // XMZ, say so and offer the Exchange page, where Funds > "Move to my wallet" returns it. Nothing
    // is moved from here: XMZ backing an open offer or a trade must stay where it is.
    property bool dexTradingXmzNoticeShown: false
    property bool dexKeylessWallet: false
    Connections {
        target: typeof dexEngine !== "undefined" ? dexEngine : null
        ignoreUnknownSignals: true
        function onDexWalletChanged() { appWindow.noticeTradingWalletXmz(); appWindow.dexUnlockFromWallet() }
    }
    // Trading keys come from the open XMZ wallet (the trading home wallet): no trading password.
    // The engine reads the spend key from the wallet object itself; devices still on
    // trading-password keys (keysFromWallet false) keep asking for that password.
    function dexUnlockFromWallet() {
        if (!currentWallet || typeof dexEngine === "undefined" || !dexEngine || typeof dexEngine.unlockDexKeysFromWallet !== "function") return
        var w = dexEngine.dexWalletStatus || {}
        if (w.keysReady === true || w.keysFromWallet !== true || w.keysBusy === true) return
        dexEngine.unlockDexKeysFromWallet(currentWallet)
    }
    function noticeTradingWalletXmz() {
        if (dexTradingXmzNoticeShown || !currentWallet || typeof dexEngine === "undefined" || !dexEngine)
            return;
        if (typeof dexPrototypeEnabled === "undefined" || !dexPrototypeEnabled)
            return;
        var w = dexEngine.dexWalletStatus || {};
        var total = Number(w.balance || 0);
        if (w.state !== "ready" || !(total > 0) || confirmationDialog.visible)
            return;
        dexTradingXmzNoticeShown = true;
        var waiting = 0, list = dexEngine.evmTrades || [];
        for (var i = 0; i < list.length; ++i)
            if (list[i].done !== true && list[i].approved !== true) ++waiting;
        confirmationDialog.title = qsTr("XMZ in your trading wallet") + translationManager.emptyString;
        confirmationDialog.text = qsTr("%1 XMZ are in your DEX trading wallet on this computer. They are yours but are not counted in the balance above.").arg(w.balance)
                + "\n\n" + qsTr("To get them back: Exchange > My orders: cancel offers you no longer want; then Funds > Move to my wallet.")
                + (waiting > 0 ? "\n\n" + qsTr("%n trade(s) from an earlier session wait for your answer under My orders.", "", waiting) : "")
                + "\n\n" + qsTr("Open the Exchange now?") + translationManager.emptyString;
        confirmationDialog.icon = StandardIcon.Information;
        confirmationDialog.onAcceptedCallback = function() {
            middlePanel.state = "Dex";
            middlePanel.flickable.contentY = 0;
        };
        confirmationDialog.onRejectedCallback = null;
        confirmationDialog.open();
    }

    onClosing: {
        close.accepted = false;
        console.log("blocking close event");
        if (!isAndroid && !dexCloseConfirmed && runningSwaps() > 0) {
            confirmationDialog.title = qsTr("Swaps are still running") + translationManager.emptyString;
            confirmationDialog.text = qsTr("%n swap(s) have not finished yet. If you close the wallet they pause: your coins stay safe, but a swap that runs out of time can only be refunded while the wallet is open. Keep the wallet open until they finish?", "", runningSwaps()) + translationManager.emptyString;
            confirmationDialog.icon = StandardIcon.Warning;
            confirmationDialog.okText = qsTr("Keep it open") + translationManager.emptyString;
            confirmationDialog.cancelText = qsTr("Close anyway") + translationManager.emptyString;
            confirmationDialog.onAcceptedCallback = function() {};
            confirmationDialog.onRejectedCallback = function() { dexCloseConfirmed = true; appWindow.close(); };
            confirmationDialog.open();
            return;
        }
        if(isAndroid) {
            console.log("blocking android exit");
            if(qrScannerEnabled)
                cameraUi.state = "Stopped"

            if(!androidCloseTapped) {
                androidCloseTapped = true;
                appWindow.showStatusMessage(qsTr("Tap again to close..."),3)

                // first close
                return;
            }


        }

        // If daemon is running - prompt user before exiting
        if(daemonManager == undefined || persistentSettings.useRemoteNode) {
            closeAccepted();
        } else if (appWindow.walletMode == 0) {
            stopDaemon(closeAccepted, true);
        } else {
            showProcessingSplash(qsTr("Checking local node status..."));
            const handler = function(running) {
                hideProcessingSplash();
                if (running && persistentSettings.askStopLocalNode) {
                    showDaemonIsRunningDialog(closeAccepted);
                } else {
                    closeAccepted();
                }
            };

            if (currentWallet) {
                handler(!currentWallet.disconnected);
            } else {
                daemonManager.runningAsync(persistentSettings.nettype, persistentSettings.blockchainDataDir, handler);
            }
        }
    }

    function closeAccepted(){
        if (isQuitting)
            return;
        isQuitting = true;
        console.log("close accepted");
        daemonManager.exit();
        p2poolManager.exit();
        closeWallet(function() {
            console.log("wallet closed, requesting final application quit");
            gracefulShutdownComplete();
        });
    }

    function onWalletCheckUpdatesComplete(version, downloadUrl, hash, firstSigner, secondSigner) {
        const alreadyAsked = updateDialog.url == downloadUrl && updateDialog.hash == hash;
        if (!alreadyAsked)
        {
            updateDialog.show(version, isMac || isWindows || isLinux ? downloadUrl : "", hash);
        }
    }

    function getBuildTag() {
        if (isMac) {
            return isARM ? "mac-armv8" : "mac-x64";
        }
        if (isWindows) {
            return oshelper.installed ? "install-win-x64" : "win-x64";
        }
        if (isLinux) {
            return "linux-x64";
        }
        return "source";
    }

    function checkUpdates() {
        const version = Version.GUI_VERSION.match(/\d+\.\d+\.\d+\.\d+/);
        if (version) {
            walletManager.checkUpdatesAsync("monero-gui", "gui", getBuildTag(), version[0]);
        } else {
            console.error("failed to parse version number", Version.GUI_VERSION);
        }
    }

    Timer {
        id: updatesTimer
        interval: 3600 * 1000
        repeat: true
        running: !disableCheckUpdatesFlag && persistentSettings.checkForUpdates
        triggeredOnStart: true
        onTriggered: checkUpdates()
    }

    function releaseFocus() {
        // Workaround to release focus from textfield when scrolling (https://bugreports.qt.io/browse/QTBUG-34867)
        if(isAndroid) {
            console.log("releasing focus")
            middlePanel.focus = true
            middlePanel.focus = false
        }
    }

    // reset label text. othewise potential privacy leak showing unlock time when switching wallets
    function clearMonzeroCardLabelText(){
        leftPanel.balanceString = "?.??"
        leftPanel.balanceFiatString = "?.??"
    }

    // some fields need an extra nudge when changing languages
    function resetLanguageFields(){
        clearMonzeroCardLabelText()
        if (currentWallet) {
            onWalletRefresh();
        }
    }

    function userActivity() {
        // register user activity
        appWindow.userLastActive = Utils.epoch();
    }

    function checkInUserActivity() {
        if(rootItem.state !== "normal") return;
        if(!persistentSettings.lockOnUserInActivity) return;
        if(passwordDialog.visible) return;
        var inputDialogVisible = inputDialog && inputDialog.visible
        var successfulTxPopupVisible = successfulTxPopup && successfulTxPopup.visible
        var informationPopupVisible = informationPopup && informationPopup.visible

        // prompt password after X seconds of inactivity
        var inactivity = Utils.epoch() - appWindow.userLastActive;
        if(inactivity < (persistentSettings.lockOnUserInActivityInterval * 60)) return;

        if (inputDialogVisible) inputDialog.close()
        remoteNodeDialog.close();
        informationPopup.close()
        txConfirmationPopup.close()
        txConfirmationPopup.clearFields()
        txConfirmationPopup.rejected()
        successfulTxPopup.close();

        if (currentWallet && currentWallet.getBackgroundSyncType() != Wallet.BackgroundSync_Off) {
            appWindow.showProcessingSplash(qsTr("Locking..."));
            currentWallet.startBackgroundSync()
            return;
        }

        passwordDialog.onAcceptedCallback = function() {
            if(walletPassword === passwordDialog.password){
                passwordDialog.close();
                if (inputDialogVisible) inputDialog.open(inputDialog.inputText)
                if (successfulTxPopupVisible) successfulTxPopup.open(successfulTxPopup.transactionID)
                if (informationPopupVisible) informationPopup.open()
            } else {
                passwordDialog.showError(qsTr("Wrong password"));
            }
        }

        passwordDialog.onRejectedCallback = function() { appWindow.showWizard(); }
        passwordDialog.open();
    }

    function getDefaultDaemonRpcPort(networkType) {
        switch (parseInt(networkType)) {
            case NetworkType.STAGENET:
                return 26175;
            case NetworkType.TESTNET:
                return 16175;
            default:
                return 6175;
        }
    }

    function changeWalletMode(mode){
        appWindow.disconnectedEpoch = 0;
        persistentSettings.walletMode = mode;
        applyWalletMode(mode);
    }

    function applyWalletMode(mode){
        if (mode < 2) {
            persistentSettings.useRemoteNode = false;

            if (middlePanel.settingsView.settingsStateViewState === "Node") {
                middlePanel.settingsView.settingsStateViewState = "Wallet"
            }
        }
        console.log("walletMode: " + (mode === 0 ? "simple": mode === 1 ? "simple (bootstrap)" : "Advanced"));
    }

    Rectangle {
        id: inactiveOverlay
        visible: blur.visible
        anchors.fill: parent
        anchors.topMargin: titleBar.height
        color: MonzeroComponents.Style.blackTheme ? "black" : "white"
        opacity: isOpenGL ? 0.3 : inputDialog.visible || splash.visible ? 0.7 : 1.0

        MonzeroEffects.ColorTransition {
            targetObj: parent
            blackColor: "black"
            whiteColor: "white"
        }

        MouseArea {
            anchors.fill: parent
            hoverEnabled: true
        }
    }

    // borders on white theme + linux
    Rectangle {
        visible: isLinux && !MonzeroComponents.Style.blackTheme && middlePanel.state !== "Merchant"
        z: parent.z + 1
        anchors.left: parent.left
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        width: 1
        color: MonzeroComponents.Style.appWindowBorderColor

        MonzeroEffects.ColorTransition {
            targetObj: parent
            blackColor: MonzeroComponents.Style.custom.accentSoft || MonzeroComponents.Style._b_appWindowBorderColor
            whiteColor: MonzeroComponents.Style.custom.accentSoft || MonzeroComponents.Style._w_appWindowBorderColor
        }
    }

    Rectangle {
        visible: isLinux && !MonzeroComponents.Style.blackTheme && middlePanel.state !== "Merchant"
        z: parent.z + 1
        anchors.right: parent.right
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        width: 1
        color: MonzeroComponents.Style.appWindowBorderColor

        MonzeroEffects.ColorTransition {
            targetObj: parent
            blackColor: MonzeroComponents.Style.custom.accentSoft || MonzeroComponents.Style._b_appWindowBorderColor
            whiteColor: MonzeroComponents.Style.custom.accentSoft || MonzeroComponents.Style._w_appWindowBorderColor
        }
    }

    Rectangle {
        visible: isLinux && !MonzeroComponents.Style.blackTheme && middlePanel.state !== "Merchant"
        z: parent.z + 1
        anchors.right: parent.right
        anchors.top: parent.top
        anchors.left: parent.left
        height: 1
        color: MonzeroComponents.Style.appWindowBorderColor

        MonzeroEffects.ColorTransition {
            targetObj: parent
            blackColor: MonzeroComponents.Style.custom.accentSoft || MonzeroComponents.Style._b_appWindowBorderColor
            whiteColor: MonzeroComponents.Style.custom.accentSoft || MonzeroComponents.Style._w_appWindowBorderColor
        }
    }

    Rectangle {
        visible: isLinux && !MonzeroComponents.Style.blackTheme && middlePanel.state !== "Merchant"
        z: parent.z + 1
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        anchors.left: parent.left
        height: 1
        color: MonzeroComponents.Style.appWindowBorderColor

        MonzeroEffects.ColorTransition {
            targetObj: parent
            blackColor: MonzeroComponents.Style.custom.accentSoft || MonzeroComponents.Style._b_appWindowBorderColor
            whiteColor: MonzeroComponents.Style.custom.accentSoft || MonzeroComponents.Style._w_appWindowBorderColor
        }
    }

    MonzeroComponents.LanguageSidebar {
        id: languageSidebar
        dragMargin: 0
        onAboutToShow: previousActiveFocusItem = activeFocusItem;
        onClosed: { if (previousActiveFocusItem) previousActiveFocusItem.forceActiveFocus() }
    }

    Loader {
        active: isMac
        sourceComponent: MonzeroComponents.MenuBar {}
    }

    Network {
        id: network
        proxyAddress: persistentSettings.getProxyAddress()
    }

    WalletManager {
        id: walletManager
        proxyAddress: persistentSettings.getProxyAddress()
    }
}
