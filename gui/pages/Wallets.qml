// Copyright (c) 2026, The Monzero Project
// Distributed under the BSD 3-Clause license.
//
// "Wallets": the user's OTHER coins (Bitcoin, Monero, Litecoin, ...), kept by the bundled
// Monzero Wallet app (its own window, its own passwords). This page only shows what the app reports
// over its local connection (otherWallets, src/wallets/OtherWalletsBridge) and opens the app's
// screens; sending and unlocking happen in the app. The XMZ wallet is not involved.

import QtQuick 2.9
import QtQuick.Layouts 1.1
import QtQuick.Controls 2.0
import moneroComponents.Clipboard 1.0

import "../components" as MonzeroComponents

Rectangle {
    id: root
    color: "transparent"
    property alias walletsHeight: mainLayout.height

    // The bridge exists in the wallet; QML tests may run without it
    readonly property var bridge: typeof otherWallets !== "undefined" ? otherWallets : null
    readonly property string status: bridge ? bridge.status : "unavailable"
    readonly property bool ready: status === "ready"
    readonly property var assets: bridge && bridge.balance && bridge.balance.assets ? bridge.balance.assets : []
    readonly property var sync: bridge && bridge.balance && bridge.balance.sync ? bridge.balance.sync : null
    readonly property string openName: bridge && bridge.currentWallet && bridge.currentWallet.name ? bridge.currentWallet.name : ""
    readonly property string openTicker: bridge && bridge.currentWallet && bridge.currentWallet.ticker ? bridge.currentWallet.ticker : ""

    Clipboard { id: clipboard }

    function onPageCompleted() {
        if (bridge)
            bridge.activate()
    }

    function open(screen, wallet) {
        if (bridge)
            bridge.show(screen || "", wallet || "")
    }

    function typeLabel(type) {
        var names = { "monero": "Monero", "bitcoin": "Bitcoin", "litecoin": "Litecoin", "ethereum": "Ethereum",
                      "bitcoinCash": "Bitcoin Cash", "nano": "Nano", "solana": "Solana", "tron": "Tron",
                      "dogecoin": "Dogecoin", "base": "Base", "arbitrum": "Arbitrum", "polygon": "Polygon",
                      "bsc": "BNB Smart Chain", "zano": "Zano", "decred": "Decred", "wownero": "Wownero" }
        return names[type] || type || ""
    }

    function badgeColor(ticker) {
        var colors = { "BTC": "#F7931A", "XMR": "#FF6600", "LTC": "#345D9D", "ETH": "#627EEA", "BNB": "#F3BA2F",
                       "SOL": "#9945FF", "TRX": "#EB0029", "DOGE": "#C2A633", "BCH": "#0AC18E", "XNO": "#209CE9" }
        return colors[ticker] || MonzeroComponents.Style.accentMuted
    }

    function syncText(s) {
        if (!s) return ""
        switch (s.state) {
        case "synced": return qsTr("Synced")
        case "syncing":
            if (s.blocksLeft !== undefined && s.blocksLeft !== null)
                return qsTr("Syncing, %1 blocks left").arg(s.blocksLeft)
            return qsTr("Syncing") + (s.progress ? " " + Math.floor(Number(s.progress) * 100) + "%" : "")
        case "starting": return qsTr("Starting")
        case "connecting": return qsTr("Connecting")
        case "connected": return qsTr("Connected")
        case "reconnecting": return qsTr("Reconnecting")
        case "not_connected": return qsTr("Not connected")
        case "failed": return qsTr("Sync failed")
        default: return qsTr("Unknown")
        }
    }

    function syncColor(s) {
        if (!s) return MonzeroComponents.Style.dimmedFontColor
        if (s.state === "synced") return MonzeroComponents.Style.green
        if (s.state === "failed" || s.state === "not_connected") return MonzeroComponents.Style.errorColor
        return MonzeroComponents.Style.warningColor
    }

    function when(t) {
        if (!t) return ""
        return Qt.formatDateTime(new Date(t * 1000), "yyyy-MM-dd hh:mm")
    }

    function shorten(v) {
        if (!v || v.length <= 22) return v || ""
        return v.substring(0, 10) + "…" + v.substring(v.length - 8)
    }

    ColumnLayout {
        id: mainLayout
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        spacing: 18

        // ---------------------------------------------------------------- header
        RowLayout {
            Layout.fillWidth: true

            ColumnLayout {
                Layout.fillWidth: true
                spacing: 3

                MonzeroComponents.Label {
                    fontSize: 25
                    text: qsTr("Wallets") + translationManager.emptyString
                }
                MonzeroComponents.TextPlain {
                    Layout.fillWidth: true
                    color: MonzeroComponents.Style.defaultFontColor
                    opacity: 0.72
                    font.pixelSize: 14
                    wrapMode: Text.Wrap
                    text: qsTr("Your other coins, kept by the Monzero Wallet app in its own window with its own passwords. This page shows them; you unlock, receive and send in the app. Your XMZ wallet is not part of it.") + translationManager.emptyString
                }
            }

            MonzeroComponents.StandardButton {
                id: openAppButton
                objectName: "walletsOpenApp"
                text: qsTr("Open app") + translationManager.emptyString
                // Hidden while the app cannot run here (no bundle, or e.g. a too old Linux)
                visible: root.status !== "unavailable" && root.status !== "error"
                onClicked: root.open("")
            }
        }

        // ---------------------------------------------------------------- status
        Rectangle {
            id: statusBox
            objectName: "walletsStatus"
            Layout.fillWidth: true
            visible: !root.ready
            Layout.preferredHeight: statusColumn.height + 28
            radius: 10
            color: MonzeroComponents.Style.titleBarButtonHoverColor
            border.width: 1
            border.color: root.status === "error" ? MonzeroComponents.Style.errorColor : MonzeroComponents.Style.inputBorderColorInActive

            ColumnLayout {
                id: statusColumn
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
                anchors.margins: 14
                spacing: 10

                MonzeroComponents.TextPlain {
                    objectName: "walletsStatusTitle"
                    Layout.fillWidth: true
                    color: MonzeroComponents.Style.defaultFontColor
                    font.pixelSize: 16
                    font.bold: true
                    wrapMode: Text.Wrap
                    text: {
                        switch (root.status) {
                        case "unavailable": return qsTr("Other coins are not available in this version yet") + translationManager.emptyString
                        case "starting": return qsTr("Starting the wallet app…") + translationManager.emptyString
                        case "connecting": return qsTr("Connecting to the wallet app…") + translationManager.emptyString
                        case "locked": return qsTr("Your wallets are locked") + translationManager.emptyString
                        case "stopped": return qsTr("The wallet app is not running") + translationManager.emptyString
                        case "error": return qsTr("The wallet app is not working") + translationManager.emptyString
                        default: return ""
                        }
                    }
                }
                MonzeroComponents.TextPlain {
                    Layout.fillWidth: true
                    color: MonzeroComponents.Style.defaultFontColor
                    opacity: 0.8
                    font.pixelSize: 14
                    wrapMode: Text.Wrap
                    text: {
                        if (root.status === "unavailable")
                            return qsTr("This download does not include the Monzero Wallet app for other coins. Your XMZ wallet works as usual.") + translationManager.emptyString
                        if (root.status === "locked")
                            return qsTr("Unlock a wallet in the Monzero Wallet app with its password. This page never asks for it.") + translationManager.emptyString
                        if (root.status === "starting" || root.status === "connecting")
                            return qsTr("This takes a few seconds the first time.") + translationManager.emptyString
                        return root.bridge ? root.bridge.message : ""
                    }
                    visible: text !== ""
                }
                RowLayout {
                    spacing: 10
                    MonzeroComponents.StandardButton {
                        objectName: "walletsUnlock"
                        visible: root.status === "locked"
                        text: qsTr("Unlock in the wallet app") + translationManager.emptyString
                        onClicked: root.open("")
                    }
                    MonzeroComponents.StandardButton {
                        objectName: "walletsStart"
                        visible: root.status === "stopped" || root.status === "error"
                        enabled: root.bridge && root.bridge.available
                        text: (root.status === "error" ? qsTr("Try again") : qsTr("Start")) + translationManager.emptyString
                        onClicked: root.bridge.start()
                    }
                }
            }
        }

        // ---------------------------------------------------------------- wallet list
        MonzeroComponents.Label {
            visible: walletRepeater.count > 0
            fontSize: 19
            text: qsTr("Your wallets") + translationManager.emptyString
        }

        Rectangle {
            Layout.fillWidth: true
            visible: walletRepeater.count > 0
            Layout.preferredHeight: walletColumn.height + 16
            radius: 10
            color: MonzeroComponents.Style.titleBarButtonHoverColor
            border.width: 1
            border.color: MonzeroComponents.Style.inputBorderColorInActive

            ColumnLayout {
                id: walletColumn
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
                anchors.margins: 8
                spacing: 0

                Repeater {
                    id: walletRepeater
                    model: root.bridge ? root.bridge.wallets : []
                    delegate: Item {
                        Layout.fillWidth: true
                        Layout.preferredHeight: 56
                        readonly property var w: modelData

                        Rectangle {
                            anchors.fill: parent
                            radius: 8
                            color: w.isCurrent ? MonzeroComponents.Style.inputBoxBackground : "transparent"
                        }
                        RowLayout {
                            anchors.fill: parent
                            anchors.leftMargin: 10
                            anchors.rightMargin: 10
                            spacing: 12

                            Rectangle {
                                Layout.preferredWidth: 38
                                Layout.preferredHeight: 38
                                radius: 19
                                color: root.badgeColor(w.ticker)
                                MonzeroComponents.TextPlain {
                                    anchors.centerIn: parent
                                    themeTransition: false
                                    color: "#FFFFFF"
                                    font.pixelSize: w.ticker && w.ticker.length > 3 ? 10 : 12
                                    font.bold: true
                                    text: w.ticker || "?"
                                }
                            }
                            ColumnLayout {
                                Layout.fillWidth: true
                                spacing: 1
                                MonzeroComponents.TextPlain {
                                    Layout.fillWidth: true
                                    horizontalAlignment: Text.AlignLeft
                                    elide: Text.ElideRight
                                    color: MonzeroComponents.Style.defaultFontColor
                                    font.pixelSize: 15
                                    font.bold: true
                                    text: w.name
                                }
                                MonzeroComponents.TextPlain {
                                    Layout.fillWidth: true
                                    horizontalAlignment: Text.AlignLeft
                                    color: MonzeroComponents.Style.defaultFontColor
                                    opacity: 0.62
                                    font.pixelSize: 12
                                    text: root.typeLabel(w.type) + (w.isCurrent ? " · " + qsTr("open") : "") + translationManager.emptyString
                                }
                            }
                            MonzeroComponents.StandardButton {
                                Layout.alignment: Qt.AlignRight | Qt.AlignVCenter
                                visible: !w.isCurrent && root.status !== "stopped" && root.status !== "unavailable"
                                small: true
                                primary: false
                                text: qsTr("Switch") + translationManager.emptyString
                                tooltip: qsTr("Opens this wallet in the wallet app; you type its password there.") + translationManager.emptyString
                                onClicked: root.open("home", w.name)
                            }
                        }
                    }
                }
            }
        }

        // ---------------------------------------------------------------- open wallet
        Rectangle {
            id: openCard
            objectName: "walletsOpenCard"
            Layout.fillWidth: true
            visible: root.ready
            Layout.preferredHeight: openColumn.height + 28
            radius: 10
            color: MonzeroComponents.Style.titleBarButtonHoverColor
            border.width: 1
            border.color: MonzeroComponents.Style.inputBorderColorInActive

            ColumnLayout {
                id: openColumn
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
                anchors.margins: 14
                spacing: 12

                RowLayout {
                    Layout.fillWidth: true
                    MonzeroComponents.TextPlain {
                        Layout.fillWidth: true
                        color: MonzeroComponents.Style.defaultFontColor
                        font.pixelSize: 18
                        font.bold: true
                        text: root.openName + (root.openTicker ? "  (" + root.openTicker + ")" : "")
                    }
                    Rectangle {
                        Layout.preferredWidth: 10
                        Layout.preferredHeight: 10
                        radius: 5
                        color: root.syncColor(root.sync)
                    }
                    MonzeroComponents.TextPlain {
                        objectName: "walletsSync"
                        color: MonzeroComponents.Style.defaultFontColor
                        font.pixelSize: 13
                        text: root.syncText(root.sync) + translationManager.emptyString
                    }
                }

                Repeater {
                    model: root.assets
                    delegate: RowLayout {
                        Layout.fillWidth: true
                        readonly property var a: modelData
                        spacing: 12
                        MonzeroComponents.TextPlain {
                            objectName: "walletsBalance"
                            color: MonzeroComponents.Style.defaultFontColor
                            font.pixelSize: 24
                            font.bold: true
                            // Strings from the app, shown as they are (never converted to numbers)
                            text: a.available + " " + a.ticker
                        }
                        ColumnLayout {
                            spacing: 1
                            MonzeroComponents.TextPlain {
                                visible: a.pending && a.pending !== "0"
                                color: MonzeroComponents.Style.warningColor
                                font.pixelSize: 12
                                text: qsTr("+ %1 %2 pending").arg(a.pending).arg(a.ticker) + translationManager.emptyString
                            }
                            MonzeroComponents.TextPlain {
                                visible: !!a.fiat
                                color: MonzeroComponents.Style.defaultFontColor
                                opacity: 0.62
                                font.pixelSize: 12
                                text: a.fiat ? ("≈ " + a.fiat.available + " " + a.fiat.currency) : ""
                            }
                        }
                        Item { Layout.fillWidth: true }
                    }
                }

                // receive address
                MonzeroComponents.TextPlain {
                    color: MonzeroComponents.Style.defaultFontColor
                    opacity: 0.62
                    font.pixelSize: 12
                    text: qsTr("Receive address") + translationManager.emptyString
                    visible: root.bridge && root.bridge.receiveAddress !== ""
                }
                RowLayout {
                    Layout.fillWidth: true
                    visible: root.bridge && root.bridge.receiveAddress !== ""
                    spacing: 10
                    TextEdit {
                        id: addressText
                        objectName: "walletsAddress"
                        Layout.fillWidth: true
                        readOnly: true
                        selectByMouse: true
                        wrapMode: Text.WrapAnywhere
                        font.family: MonzeroComponents.Style.fontMonoRegular.name
                        font.pixelSize: 13
                        color: MonzeroComponents.Style.defaultFontColor
                        selectionColor: MonzeroComponents.Style.textSelectionColor
                        text: root.bridge ? root.bridge.receiveAddress : ""
                    }
                    MonzeroComponents.StandardButton {
                        objectName: "walletsCopy"
                        small: true
                        primary: false
                        text: qsTr("Copy") + translationManager.emptyString
                        onClicked: {
                            clipboard.setText(addressText.text)
                            appWindow.showStatusMessage(qsTr("Address copied to clipboard") + translationManager.emptyString, 3)
                        }
                    }
                }

                Flow {
                    Layout.fillWidth: true
                    spacing: 10
                    MonzeroComponents.StandardButton {
                        objectName: "walletsReceive"
                        primary: false
                        text: qsTr("Receive") + translationManager.emptyString
                        onClicked: root.open("receive")
                    }
                    MonzeroComponents.StandardButton {
                        objectName: "walletsSend"
                        primary: false
                        text: qsTr("Send") + translationManager.emptyString
                        tooltip: qsTr("Opens the Send screen in the wallet app. Nothing is filled in or sent from here.") + translationManager.emptyString
                        onClicked: root.open("send")
                    }
                    MonzeroComponents.StandardButton {
                        objectName: "walletsHistory"
                        primary: false
                        text: qsTr("History") + translationManager.emptyString
                        onClicked: root.open("history")
                    }
                    MonzeroComponents.StandardButton {
                        objectName: "walletsSwitch"
                        primary: false
                        text: qsTr("Switch wallet") + translationManager.emptyString
                        onClicked: root.open("wallets")
                    }
                }
            }
        }

        // ---------------------------------------------------------------- history
        MonzeroComponents.Label {
            visible: root.ready
            fontSize: 19
            text: qsTr("Recent transactions") + translationManager.emptyString
        }

        Rectangle {
            Layout.fillWidth: true
            visible: root.ready
            Layout.preferredHeight: historyColumn.height + 16
            radius: 10
            color: MonzeroComponents.Style.titleBarButtonHoverColor
            border.width: 1
            border.color: MonzeroComponents.Style.inputBorderColorInActive

            ColumnLayout {
                id: historyColumn
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
                anchors.margins: 8
                spacing: 0

                MonzeroComponents.TextPlain {
                    Layout.fillWidth: true
                    Layout.margins: 12
                    visible: historyRepeater.count === 0
                    color: MonzeroComponents.Style.defaultFontColor
                    opacity: 0.65
                    font.pixelSize: 14
                    text: qsTr("No transactions in this wallet yet.") + translationManager.emptyString
                }

                Repeater {
                    id: historyRepeater
                    model: root.bridge ? root.bridge.history : []
                    delegate: RowLayout {
                        Layout.fillWidth: true
                        Layout.preferredHeight: 40
                        Layout.leftMargin: 10
                        Layout.rightMargin: 10
                        readonly property var t: modelData
                        spacing: 12
                        MonzeroComponents.TextPlain {
                            Layout.preferredWidth: 20
                            color: t.direction === "in" ? MonzeroComponents.Style.green : MonzeroComponents.Style.defaultFontColor
                            font.pixelSize: 16
                            font.bold: true
                            text: t.direction === "in" ? "↓" : "↑"
                        }
                        MonzeroComponents.TextPlain {
                            Layout.preferredWidth: 140
                            color: MonzeroComponents.Style.defaultFontColor
                            opacity: 0.72
                            font.pixelSize: 13
                            text: root.when(t.time)
                        }
                        MonzeroComponents.TextPlain {
                            Layout.fillWidth: true
                            color: MonzeroComponents.Style.defaultFontColor
                            font.pixelSize: 14
                            font.bold: true
                            text: (t.direction === "in" ? "+" : "−") + t.amount + " " + t.ticker
                        }
                        MonzeroComponents.TextPlain {
                            color: t.pending ? MonzeroComponents.Style.warningColor : MonzeroComponents.Style.defaultFontColor
                            opacity: t.pending ? 1 : 0.62
                            font.pixelSize: 12
                            text: (t.pending ? qsTr("pending")
                                             : (t.confirmations !== undefined && t.confirmations !== null
                                                ? qsTr("%1 confirmations").arg(t.confirmations) : "")) + translationManager.emptyString
                        }
                    }
                }

                MonzeroComponents.TextPlain {
                    Layout.margins: 10
                    visible: root.bridge && root.bridge.historyTotal > historyRepeater.count
                    color: MonzeroComponents.Style.defaultFontColor
                    opacity: 0.62
                    font.pixelSize: 12
                    text: qsTr("Showing the last %1 of %2. The full list is under History in the app.")
                          .arg(historyRepeater.count).arg(root.bridge ? root.bridge.historyTotal : 0) + translationManager.emptyString
                }
            }
        }

        Item { Layout.preferredHeight: 10 }
    }
}
