// Copyright (c) 2026, The Monzero Project
// Distributed under the BSD 3-Clause license.
//
// Trading straight from the Monzero Wallet app's wallets (the Wallets area): the wallet this pair's
// coin trades from (chosen here; the app's preferred one by default), its balance, and the order
// waiting for the user's PIN in the app. Without a wallet on that network, trading waits until one
// is created or restored there.
import QtQuick 2.9
import QtQuick.Layouts 1.1

import "." as M
import "dexExchange.js" as X

Rectangle {
    id: tf
    property var ex
    property bool full: false     // the Funds tab: the address and the whole explanation
    readonly property string network: ex.tradeNetwork(ex.coin)
    readonly property var wallets: ex.appWalletsOn(network)
    readonly property var chosen: ex.tradeWallet || ({})
    readonly property bool hasWallet: (chosen.name || "") !== ""
    readonly property var order: ex.dex && ex.dex.walletOrder ? ex.dex.walletOrder : ({})
    readonly property string netName: network === "SOL" ? qsTr("Solana") : network === "BNB" ? qsTr("BNB Smart Chain") : qsTr("Ethereum")
    readonly property string coinLabel: ex.coin === "USDT-BSC" ? "USDT" : ex.coin

    implicitWidth: 300
    implicitHeight: col.implicitHeight + 20
    radius: 8
    color: M.Style.surfaceRaised
    border.color: !ex.appCanTrade || !hasWallet ? M.Style.warningColor : M.Style.accentMuted

    Column {
        id: col
        anchors.left: parent.left; anchors.right: parent.right; anchors.top: parent.top; anchors.margins: 10
        spacing: 6
        RowLayout {
            width: col.width
            spacing: 8
            Text { text: qsTr("Trade from"); font.pixelSize: 13; font.family: M.Style.fontMedium.name; color: M.Style.defaultFontColor }
            Repeater {
                model: ex.appCanTrade ? tf.wallets : []
                M.StandardButton {
                    objectName: "tradeFrom_" + modelData.name
                    small: true
                    primary: modelData.name === (tf.chosen.name || "")
                    text: modelData.name
                    onClicked: tf.ex.chooseTradeWallet(tf.ex.coin, modelData.name)
                }
            }
            M.StandardButton {
                objectName: "tradeFromStart"
                visible: !ex.appCanTrade && ex.appAvailable && !(ex.apps && (ex.apps.status === "starting" || ex.apps.status === "connecting"))
                small: true
                text: qsTr("Start Monzero Wallet")
                onClicked: tf.ex.startApp()
            }
            Item { Layout.fillWidth: true }
            Text {
                objectName: "tradeFromBalance"
                visible: ex.appCanTrade && tf.hasWallet
                font.pixelSize: 13; color: M.Style.defaultFontColor
                text: ex.coinBalance >= 0 ? X.plain(ex.coinBalance, 8) + " " + tf.coinLabel + (ex.coinUsd > 0 ? "  ≈ " + X.usd(ex.coinBalance * ex.coinUsd) : "")
                                          : qsTr("Reading the balance…")
            }
        }
        M.LineEdit {
            objectName: "tradeFromAddress"
            width: col.width
            visible: tf.full && ex.appCanTrade && tf.hasWallet
            readOnly: true; copyButton: true; fontSize: 12
            text: tf.chosen.address || ""
        }
        Text {
            objectName: "tradeFromNote"
            width: col.width; wrapMode: Text.WordWrap; font.pixelSize: 12
            color: !ex.appCanTrade || !tf.hasWallet ? M.Style.warningColor : M.Style.dimmedFontColor
            text: {
                if (!ex.appCanTrade) {
                    if (ex.apps && (ex.apps.status === "starting" || ex.apps.status === "connecting")) return qsTr("Starting Monzero Wallet…")
                    if (ex.apps && ex.apps.apiVersion > 0 && ex.apps.apiVersion < 3) return qsTr("This Monzero Wallet app is too old to trade from your wallets. Update Monzero.")
                    return qsTr("Trades run straight from your wallets in Monzero Wallet (the Wallets area). Start it to choose one.")
                }
                if (!tf.hasWallet) return qsTr("Monzero Wallet has no %1 wallet yet. Create or restore one in the Wallets area before you trade: orders run straight from it.").arg(tf.netName)
                var gas = tf.network === "SOL" ? "SOL" : tf.network
                if (!tf.full) return qsTr("Each order is confirmed in Monzero Wallet with your PIN. Keep a little %1 there for network fees.").arg(gas)
                return qsTr("Each order shows in Monzero Wallet first: confirm it there with your PIN or wallet password. The trade then locks from this wallet, and what you get, or a refund, comes back to it by itself, without asking again. Sends from it wait while one of its trades runs. Keep a little %1 in it for network fees.").arg(gas)
            }
        }
        // The order waiting in Monzero Wallet, and how it ended
        RowLayout {
            width: col.width
            visible: (tf.order.state || "") !== ""
            Text {
                objectName: "tradeFromOrder"
                Layout.fillWidth: true; Layout.preferredWidth: 100; wrapMode: Text.WordWrap; font.pixelSize: 13
                readonly property string first: String(tf.order.text || "").split("\n")[0]
                color: tf.order.state === "declined" || tf.order.state === "failed" ? "#E5677A" : M.Style.defaultFontColor
                text: tf.order.state === "asking" ? qsTr("Confirm \"%1\" in the Monzero Wallet window (it asks for your PIN or wallet password).").arg(first)
                    : tf.order.state === "placing" ? qsTr("Confirmed. Placing \"%1\"…").arg(first)
                    : tf.order.state === "placed" ? qsTr("\"%1\" was placed from \"%2\".").arg(first).arg(tf.order.wallet || "")
                    : (tf.order.error || qsTr("The order was not placed."))
            }
            M.StandardButton {
                objectName: "tradeFromOrderClose"
                visible: tf.order.state !== "asking" && tf.order.state !== "placing"
                small: true; primary: false; text: qsTr("OK")
                onClicked: tf.ex.dex.clearWalletOrder()
            }
        }
    }
}
