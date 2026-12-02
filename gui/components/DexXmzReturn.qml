import QtQuick 2.9
import QtQuick.Controls 2.2
import QtQuick.Layouts 1.1

import "." as M

// Moving trading XMZ back out, the one way every DEX screen does it:
//  - it goes only to the trading "home" wallet (DexEngine::xmzHomeAddress), never to whichever
//    wallet happens to be open; the first time, the user confirms the open wallet as home;
//  - the address is shown before anything is sent;
//  - "sent" is said only when the wallet answered, with the transaction ID; otherwise the error.
Popup {
    id: back
    objectName: "dexXmzReturnDialog"
    property var dex: null          // DexEngine
    property string amount: ""      // XMZ, empty: all of it
    property string openAddress: "" // primary address of the wallet open in the GUI ("" if none)
    readonly property var wallet: dex ? (dex.dexWalletStatus || ({})) : ({})
    readonly property string home: wallet.homeAddress || ""
    readonly property var lastSend: wallet.lastSend || ({})
    // step: confirm | change | waiting | done | refused
    property string step: "confirm"
    property string sentBefore: ""
    property string refusal: ""
    readonly property string destination: home !== "" ? home : openAddress
    readonly property bool openDiffers: home !== "" && openAddress !== "" && openAddress !== home

    function start(xmz, open) {
        amount = xmz || ""; openAddress = open || ""; step = "confirm"; refusal = ""
        back.open()
    }
    function send() {
        if (home === "" && (openAddress === "" || !dex.setXmzHomeAddress(openAddress))) {
            refusal = qsTr("This wallet's address could not be saved as your trading home wallet."); step = "refused"; return
        }
        sentBefore = lastSend.id || ""
        if (dex.returnXmzHome(amount)) step = "waiting"
        else { refusal = qsTr("That could not start now (the trading wallet is busy or not ready). Nothing was sent; try again in a moment."); step = "refused" }
    }
    onLastSendChanged: if (step === "waiting" && (lastSend.id || "") !== sentBefore && lastSend.state !== "sending") step = "done"
    function shortAddress(a) { return a.length > 24 ? a.slice(0, 12) + "…" + a.slice(-10) : a }

    modal: true; focus: true; closePolicy: step === "waiting" ? Popup.NoAutoClose : Popup.CloseOnEscape
    // Centred on the whole window (in a test without one: on the item it is declared in)
    Component.onCompleted: if (Overlay.overlay) parent = Overlay.overlay
    x: parent ? Math.round((parent.width - width) / 2) : 0; y: parent ? Math.round((parent.height - height) / 2) : 0
    width: Math.min(600, (parent ? parent.width : 640) - 40); padding: 24
    background: Rectangle { color: "#202b36"; radius: 10; border.color: "#526b80" }

    contentItem: ColumnLayout {
        spacing: 12
        M.TextPlain {
            text: back.step === "done" && back.lastSend.state === "sent" ? qsTr("XMZ sent back")
                : back.step === "change" ? qsTr("Change your trading home wallet?") : qsTr("Move your trading XMZ back?")
            font.bold: true; font.pixelSize: 20; color: "#f0f5fa"; themeTransition: false
        }
        // ---- confirm: where it goes
        M.TextPlain {
            objectName: "dexXmzReturnText"
            visible: back.step === "confirm"
            Layout.fillWidth: true; wrapMode: Text.WordWrap; color: "#f0f5fa"; themeTransition: false
            text: (back.amount !== "" ? qsTr("%1 XMZ").arg(back.amount) : qsTr("All of your trading XMZ (%1 XMZ ready)").arg(back.wallet.unlocked || "0"))
                + " " + (back.home !== "" ? qsTr("goes to your trading home wallet:") : qsTr("goes to the wallet open now. It becomes your trading home wallet: XMZ from trading always goes back to it."))
        }
        M.LineEdit {
            objectName: "dexXmzReturnAddress"
            visible: back.step === "confirm" || back.step === "change"
            Layout.fillWidth: true; readOnly: true; copyButton: true; fontSize: 12
            text: back.step === "change" ? back.openAddress : back.destination
        }
        M.TextPlain {
            objectName: "dexXmzReturnOtherWallet"
            visible: back.step === "confirm" && back.openDiffers
            Layout.fillWidth: true; wrapMode: Text.WordWrap; color: "#ffcf70"; themeTransition: false
            text: qsTr("This is not the wallet open now (%1). The XMZ shows in the wallet with the address above.").arg(back.shortAddress(back.openAddress))
        }
        M.TextPlain {
            visible: back.step === "confirm" && back.destination === ""
            Layout.fillWidth: true; wrapMode: Text.WordWrap; color: "#ffcf70"; themeTransition: false
            text: qsTr("Open the XMZ wallet the coins should go to first.")
        }
        M.TextPlain {
            visible: back.step === "change"
            Layout.fillWidth: true; wrapMode: Text.WordWrap; color: "#f0f5fa"; themeTransition: false
            text: qsTr("From now on, XMZ from trading goes back to the wallet open now (above) instead of %1.").arg(back.shortAddress(back.home))
        }
        // ---- waiting / result
        M.TextPlain {
            objectName: "dexXmzReturnResult"
            visible: back.step === "waiting" || back.step === "done" || back.step === "refused"
            Layout.fillWidth: true; wrapMode: Text.WordWrap; themeTransition: false
            color: back.step === "done" && back.lastSend.state === "sent" || back.step === "waiting" ? "#f0f5fa" : "#ff8a8a"
            text: back.step === "waiting" ? qsTr("Sending to %1…").arg(back.shortAddress(back.destination))
                : back.step === "refused" ? back.refusal
                : back.lastSend.state === "sent" ? qsTr("Sent to %1. It shows in that wallet's balance after a few minutes and can be spent after about 20 minutes. Transaction ID:").arg(back.shortAddress(back.lastSend.to || ""))
                : back.lastSend.state === "unknown" ? (back.lastSend.error || "")
                : qsTr("Not sent: %1. Your XMZ is still in the trading wallet.").arg(back.lastSend.error || qsTr("unknown error"))
        }
        Repeater {
            model: back.step === "done" && back.lastSend.state === "sent" ? (back.lastSend.txHashes || []) : []
            delegate: M.LineEdit { objectName: "dexXmzReturnTxid"; Layout.fillWidth: true; readOnly: true; copyButton: true; fontSize: 12; text: modelData }
        }
        RowLayout {
            Layout.alignment: Qt.AlignRight; spacing: 12
            M.StandardButton {
                objectName: "dexXmzReturnChange"
                visible: back.step === "confirm" && back.openDiffers
                primary: false; text: qsTr("Use the open wallet instead…")
                onClicked: back.step = "change"
            }
            M.StandardButton {
                objectName: "dexXmzReturnClose"
                visible: back.step !== "waiting"
                primary: false
                text: back.step === "done" || back.step === "refused" ? qsTr("Close") : qsTr("Cancel")
                onClicked: back.step === "change" ? back.step = "confirm" : back.close()
            }
            M.StandardButton {
                objectName: "dexXmzReturnGo"
                visible: back.step === "confirm"
                text: qsTr("Move it back")
                enabled: back.wallet.state === "ready" && back.wallet.busy !== true && back.destination !== ""
                    && (back.amount !== "" || Number(back.wallet.unlocked) > 0)
                onClicked: back.send()
            }
            M.StandardButton {
                objectName: "dexXmzReturnChangeGo"
                visible: back.step === "change"
                text: qsTr("Use this wallet")
                onClicked: {
                    if (back.dex.setXmzHomeAddress(back.openAddress)) { back.step = "confirm"; return }
                    back.refusal = qsTr("The open wallet's address could not be saved as your trading home wallet."); back.step = "refused"
                }
            }
        }
    }
}
