import QtQuick 2.9
import QtQuick.Layouts 1.1

import "." as MonzeroComponents

// One trade in plain words: what is being swapped, four steps with the current one marked, what is
// happening now, when a refund becomes possible, and the single approval the trade needs.
// `trade` is the status the engine reports (configured, state, snapshot{role, stage, done, offer,
// deadlines}, canApprove, busy, commitment). The card only asks: approve() and refresh().
Rectangle {
    id: card

    property var trade: ({})
    readonly property var t: trade || ({})
    property string coin: "BNB"
    property int coinDecimals: 18
    property string errorText: ""
    readonly property var snapshot: t.snapshot || ({})
    readonly property bool buyer: snapshot.role === "owner"     // pays the coin, receives XMZ
    readonly property var progress: stepFor(snapshot.role, snapshot.stage) || ({ step: 0, refund: false, now: "" })
    property bool confirmed: false

    // The user's own wallet (MetaMask), optional: shown as the place to fund from and pay out to
    property string externalWallet: ""
    // The Monzero Wallet app's wallet for this coin (Wallets area), optional: "" = none or the app is
    // not running. appPayment = otherWallets.payment; appCanPay = the app answers pay requests.
    property string appWalletName: ""
    property bool appCanPay: false
    property var appPayment: ({})
    property bool appAvailable: false        // the app is installed (it can be started)
    property string payoutWalletName: ""     // set when externalWallet is that app wallet's address
    signal payFromApp(string amount, string to)
    signal startApp()
    signal approve(string commitment)
    signal refresh()
    signal payoutRequested()

    color: MonzeroComponents.Style.surfaceRaised
    radius: 8
    border.color: progress.refund ? MonzeroComponents.Style.warningColor : MonzeroComponents.Style.accentMuted
    implicitHeight: column.implicitHeight + 40
    onTradeChanged: if (!trade || trade.canApprove !== true) confirmed = false

    // {step 0..4 (4 = swapped), refund, now, finished}: where the trade is, in the trader's words.
    // A refunded or cancelled trade stops at the step it reached.
    function stepFor(role, stage) {
        var owner = {
            "Start": [1, false, qsTr("Waiting for your approval to lock your %1.").arg(coin)],
            "LockSent": [1, false, qsTr("Locking your %1 in the swap…").arg(coin)],
            "Locked": [2, false, card.b(qsTr("Your %1 is locked. Waiting for the seller to lock their XMZ.")).arg(coin)],
            "ReadySent": [3, false, card.b(qsTr("The seller's XMZ is locked. Releasing the trade…"))],
            "Ready": [3, false, card.b(qsTr("The seller's XMZ is locked. Waiting for them to collect the %1, which hands you the XMZ.")).arg(coin)],
            "Sweeping": [3, false, card.b(qsTr("The seller collected. Moving your XMZ into your wallet…"))],
            "Done(Swapped)": [4, false, card.b(qsTr("Done. The XMZ is in your wallet."))],
            "RefundSent": [2, true, qsTr("The trade did not finish in time. Refunding your %1…").arg(coin)],
            "Done(Refunded)": [2, true, qsTr("Refunded. Your %1 is back in your account.").arg(coin), true],
            "Done(Aborted)": [1, true, qsTr("Cancelled before anything was locked. Nothing moved."), true]
        }
        var claimer = {
            "WaitingForEvmLock": [1, false, qsTr("Waiting for the buyer to lock their %1.").arg(coin)],
            "XmzLockSent": [2, false, card.b(qsTr("The buyer's %1 is locked. Locking your XMZ…")).arg(coin)],
            "XmzLocked": [2, false, card.b(qsTr("Your XMZ is locked. Waiting for the buyer to confirm it."))],
            "ClaimSent": [3, false, qsTr("Collecting your %1…").arg(coin)],
            "Done(Swapped)": [4, false, qsTr("Done. The %1 is in your account.").arg(coin)],
            "WaitingForRefund": [3, true, card.b(qsTr("Too close to the deadline to collect safely. Your XMZ comes back after the refund time."))],
            "SweepingBack": [3, true, card.b(qsTr("The buyer took their refund. Taking your XMZ back…"))],
            "Done(Refunded)": [3, true, card.b(qsTr("Refunded. Your XMZ is back in your wallet.")), true],
            "Done(Aborted)": [1, true, qsTr("Cancelled before anything was locked. Nothing moved."), true]
        }
        var row = (role === "owner" ? owner : claimer)[stage]
        if (!row) return { step: 0, refund: false, now: stage ? qsTr("Working on it (%1).").arg(stage) : qsTr("Loading the trade…") }
        return { step: row[0], refund: row[1], now: row[2], finished: row[0] === 4 || row[3] === true }
    }

    function atomic(text, decimals) {
        var n = Number(text) / Math.pow(10, decimals)
        if (!isFinite(n)) return "?"
        var s = n.toFixed(Math.min(decimals, 8))
        s = s.indexOf(".") < 0 ? s : s.replace(/0+$/, "").replace(/\.$/, "")
        var parts = s.split(".")
        var whole = parts[0], out = ""
        while (whole.length > 3) { out = "," + whole.slice(-3) + out; whole = whole.slice(0, -3) }
        parts[0] = whole + out
        return parts.join(".")
    }
    // Base units (a decimal string, no float) -> the exact coin amount, e.g. "1500000000000000", 18 -> "0.0015"
    function exact(units, decimals) {
        var u = String(units || "").replace(/^0+/, "")
        if (!/^[0-9]*$/.test(u)) return ""
        if (u === "") return ""
        while (u.length <= decimals) u = "0" + u
        var whole = u.slice(0, u.length - decimals), frac = u.slice(u.length - decimals).replace(/0+$/, "")
        return frac === "" ? whole : whole + "." + frac
    }
    // One line about the last Monzero Wallet payment to `to` ("" when there is none)
    function appPaymentLine(p, to) {
        if (!p || !p.state || (p.to && p.to !== to)) return ""
        var what = p.amount ? p.amount + " " + (p.coin === "USDT-BSC" ? "USDT" : p.coin) : ""
        switch (p.state) {
        case "requesting": return qsTr("Asking Monzero Wallet…")
        case "waiting": return qsTr("Confirm the payment of %1 in the Monzero Wallet window (it asks for your PIN or wallet password).").arg(what)
        case "sending": return qsTr("Monzero Wallet is sending %1…").arg(what)
        case "sent": return qsTr("Monzero Wallet sent %1. Transaction: %2. The trade continues once it arrives.").arg(what).arg(p.txid || "—")
        case "declined": return p.error || qsTr("Cancelled in Monzero Wallet. Nothing was sent.")
        default: return p.error || qsTr("The payment did not go through.")
        }
    }
    function when(seconds) {
        var t = Number(seconds)
        if (!(t > 0)) return ""
        return Qt.formatDateTime(new Date(t * 1000), "d MMM, HH:mm")
    }
    readonly property string coinAmount: snapshot.offer ? atomic(snapshot.offer.value, coinDecimals) + " " + coin : ""
    // The trade's private coin: XMZ, or XMR on a Monero pair (12 places)
    readonly property string base: snapshot.offer && snapshot.offer.privateCoin === "XMR" ? "XMR" : "XMZ"
    function b(t) { return base === "XMZ" ? t : String(t).replace(/XMZ/g, base) }
    readonly property string xmzAmount: snapshot.offer ? atomic(snapshot.offer.xmzAmount, base === "XMR" ? 12 : 11) + " " + base : ""

    ColumnLayout {
        id: column
        anchors.fill: parent
        anchors.margins: 20
        spacing: 14

        RowLayout {
            Layout.fillWidth: true
            MonzeroComponents.Label {
                objectName: "tradeTitle"
                fontSize: 20
                text: card.progress.step === 4 ? (card.buyer ? qsTr("Bought %1").arg(card.xmzAmount) : qsTr("Sold %1").arg(card.xmzAmount))
                    : card.buyer ? qsTr("Buying %1").arg(card.xmzAmount) : qsTr("Selling %1").arg(card.xmzAmount)
            }
            Item { Layout.fillWidth: true }
            MonzeroComponents.StandardButton {
                small: true; primary: false
                enabled: card.t.busy !== true
                text: card.t.busy === true ? qsTr("Updating…") : qsTr("Refresh")
                onClicked: card.refresh()
            }
        }
        MonzeroComponents.TextPlain { themeTransition: false;
            objectName: "tradeSummary"
            Layout.fillWidth: true; wrapMode: Text.Wrap
            color: MonzeroComponents.Style.dimmedFontColor
            text: (card.progress.step === 4 ? qsTr("You paid %1 and received %2.") : qsTr("You pay %1 and receive %2."))
                .arg(card.buyer ? card.coinAmount : card.xmzAmount).arg(card.buyer ? card.xmzAmount : card.coinAmount)
        }

        // Four steps
        RowLayout {
            Layout.fillWidth: true
            spacing: 6
            Repeater {
                model: card.buyer
                    ? [qsTr("Agreed"), qsTr("You lock %1").arg(card.coin), card.b(qsTr("Seller locks XMZ")), card.b(qsTr("XMZ arrives"))]
                    : [qsTr("Agreed"), qsTr("Buyer locks %1").arg(card.coin), card.b(qsTr("You lock XMZ")), qsTr("%1 arrives").arg(card.coin)]
                delegate: ColumnLayout {
                    objectName: "step_" + index
                    // done: before the current step; current: the step in progress
                    property bool done: index < card.progress.step
                    property bool current: index === card.progress.step && !card.progress.finished
                    Layout.fillWidth: true
                    Layout.preferredWidth: 1                                  // four equal columns
                    spacing: 6
                    Rectangle {
                        Layout.fillWidth: true; height: 6; radius: 3
                        color: parent.done ? MonzeroComponents.Style.accent
                             : parent.current ? (card.progress.refund ? MonzeroComponents.Style.warningColor : MonzeroComponents.Style.accentMuted)
                             : MonzeroComponents.Style.moneroGrey
                    }
                    MonzeroComponents.TextPlain { themeTransition: false;
                        Layout.fillWidth: true; wrapMode: Text.Wrap; font.pixelSize: 12
                        text: (parent.done ? "✓ " : "") + modelData
                        color: parent.done || parent.current ? MonzeroComponents.Style.defaultFontColor : MonzeroComponents.Style.dimmedFontColor
                    }
                }
            }
        }

        MonzeroComponents.TextPlain { themeTransition: false;
            objectName: "tradeNow"
            Layout.fillWidth: true; wrapMode: Text.Wrap
            font.pixelSize: 16
            color: card.progress.refund ? MonzeroComponents.Style.warningColor : MonzeroComponents.Style.defaultFontColor
            text: card.t.awaitingFunding && card.t.awaitingFunding.missingWei
                  ? (card.t.fromWallet === true ? qsTr("Approved. Waiting for enough %1 (and network fees) in your wallet; then the app locks it.").arg(card.coin)
                                               : qsTr("Approved. Waiting for the %1 to arrive in this trade's account; then the app locks it.").arg(card.coin))
                  : card.progress.now
        }
        // From the user's own wallet (Monzero Wallet app): it locks from there and pays back into it
        MonzeroComponents.TextPlain { themeTransition: false;
            objectName: "tradeFromWallet"
            Layout.fillWidth: true; wrapMode: Text.Wrap; font.pixelSize: 13
            color: MonzeroComponents.Style.dimmedFontColor
            visible: card.t.fromWallet === true
            readonly property var w: card.t.wallet || ({})
            text: card.progress.finished === true
                  ? qsTr("Done. Your Monzero Wallet \"%1\" holds the result: nothing to pay out.").arg(w.wallet || "")
                  : qsTr("Runs from your Monzero Wallet \"%1\". Its refund or payment arrives there by itself; sends from that wallet wait until the trade has finished.").arg(w.wallet || "")
        }
        MonzeroComponents.TextPlain { themeTransition: false;
            objectName: "tradeRefundTime"
            Layout.fillWidth: true; wrapMode: Text.Wrap; font.pixelSize: 13
            color: MonzeroComponents.Style.dimmedFontColor
            visible: card.progress.step > 0 && !card.progress.finished && text !== ""
            text: {
                var d = card.snapshot.deadlines
                if (!d || !card.when(d.timeout2)) return ""
                return card.buyer ? qsTr("If the trade doesn't finish, your %1 can be refunded from %2.").arg(card.coin).arg(card.when(d.timeout2))
                                  : card.b(qsTr("The %1 must be collected before %2; after that your XMZ comes back.")).arg(card.coin).arg(card.when(d.timeout2))
            }
        }

        // The one approval
        Rectangle {
            objectName: "approvalBox"
            Layout.fillWidth: true
            visible: card.t.canApprove === true
            color: "transparent"; radius: 6
            border.color: MonzeroComponents.Style.accent
            implicitHeight: approvalColumn.implicitHeight + 24
            ColumnLayout {
                id: approvalColumn
                anchors.left: parent.left; anchors.right: parent.right; anchors.top: parent.top; anchors.margins: 12
                spacing: 10
                MonzeroComponents.TextPlain { themeTransition: false; color: MonzeroComponents.Style.defaultFontColor;
                    Layout.fillWidth: true; wrapMode: Text.Wrap
                    text: qsTr("Approve this trade: %1 goes into the swap and you get %2, or your %1 back after the refund time. After you approve, the app does the remaining steps by itself.")
                        .arg(card.buyer ? card.coinAmount : card.xmzAmount).arg(card.buyer ? card.xmzAmount : card.coinAmount)
                }
                MonzeroComponents.CheckBox {
                    objectName: "approvalConfirm"
                    text: qsTr("I checked the amounts")
                    toggleOnClick: false
                    checked: card.confirmed
                    onClicked: card.confirmed = !card.confirmed
                }
                MonzeroComponents.StandardButton {
                    objectName: "approveButton"
                    // Allowed while a step runs: the trade job queues the approval and sends it next
                    enabled: card.confirmed && card.t.approvalPending !== true
                    text: card.t.approvalPending === true ? qsTr("Approval queued…") : qsTr("Approve trade")
                    onClicked: card.approve(card.t.commitment)
                }
            }
        }

        // Funding: the trade's own account needs more before it can lock (e.g. from MetaMask)
        Rectangle {
            id: fundingBox
            objectName: "fundingBox"
            readonly property var need: card.t.awaitingFunding || ({})
            readonly property string missing: need.missingWei ? card.atomic(need.missingWei, card.coinDecimals) : ""
            readonly property string account: card.t.account || ""
            readonly property int chainId: card.snapshot.offer ? Number(card.snapshot.offer.chainId) : 0
            // The network to pick in MetaMask; a wrong one would send the coin somewhere the trade cannot see
            readonly property string network: chainId === 1 ? qsTr("Ethereum Mainnet") : chainId === 56 ? qsTr("BNB Smart Chain")
                : chainId === 11155111 ? qsTr("Sepolia (test network)") : chainId === 97 ? qsTr("BNB Smart Chain Testnet")
                : chainId === 501000101 ? qsTr("Solana") : chainId === 501000102 ? qsTr("Solana Devnet (test network)") : qsTr("chain %1").arg(chainId)
            readonly property bool solana: chainId >= 501000101 && chainId <= 501000103
            Layout.fillWidth: true
            // never a payment request for an unknown network; a trade from the user's own wallet needs none
            visible: missing !== "" && account !== "" && chainId > 0 && card.t.fromWallet !== true
            color: "transparent"; radius: 6
            border.color: MonzeroComponents.Style.warningColor
            implicitHeight: fundingRow.implicitHeight + 24
            RowLayout {
                id: fundingRow
                anchors.left: parent.left; anchors.right: parent.right; anchors.top: parent.top; anchors.margins: 12
                spacing: 14
                Image {
                    objectName: "fundingQr"
                    Layout.preferredWidth: 132; Layout.preferredHeight: 132
                    smooth: false; fillMode: Image.PreserveAspectFit
                    // EIP-681 payment request: MetaMask mobile fills in the address, network and amount
                    // Solana Pay on SOL (amount in SOL), EIP-681 elsewhere (amount in wei)
                    source: !fundingBox.visible ? "" : fundingBox.solana ? "image://qrcode/solana:" + fundingBox.account + "?amount=" + fundingBox.missing
                          : "image://qrcode/ethereum:" + fundingBox.account + "@" + fundingBox.chainId + "?value=" + fundingBox.need.missingWei
                }
                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: 6
                    MonzeroComponents.TextPlain { themeTransition: false; color: MonzeroComponents.Style.defaultFontColor
                        objectName: "fundingAmount"
                        Layout.fillWidth: true; wrapMode: Text.Wrap; font.pixelSize: 15
                        text: qsTr("Fund this trade: send %1 %2").arg(fundingBox.missing).arg(card.coin)
                    }
                    MonzeroComponents.TextPlain { themeTransition: false; color: MonzeroComponents.Style.dimmedFontColor
                        Layout.fillWidth: true; wrapMode: Text.Wrap; font.pixelSize: 12
                        text: (fundingBox.solana ? qsTr("Scan the code with your Solana wallet, or send to this address from any wallet on %1.").arg(fundingBox.network)
                              : card.externalWallet ? qsTr("From your MetaMask (%1): scan the code with MetaMask mobile, or send to this address from MetaMask on %2.").arg(card.externalWallet.slice(0, 6) + "…" + card.externalWallet.slice(-4)).arg(fundingBox.network)
                                                   : qsTr("Scan the code with MetaMask mobile, or send to this address from any wallet on %1.").arg(fundingBox.network))
                              + " " + qsTr("This is the trade's own account in this app; it covers the swap and its network fees. Nothing is locked until it arrives.")
                    }
                    MonzeroComponents.LineEdit {
                        objectName: "fundingAccount"
                        Layout.fillWidth: true
                        readOnly: true; copyButton: true; fontSize: 13
                        text: fundingBox.account
                    }
                    // From the Monzero Wallet app (Wallets area): the app shows the payment and asks its PIN
                    RowLayout {
                        objectName: "fundingFromApp"
                        Layout.fillWidth: true
                        visible: card.appAvailable
                        spacing: 10
                        readonly property string amount: card.exact(fundingBox.need.missingWei, card.coinDecimals)
                        readonly property string state: (card.appPayment || {}).state || ""
                        readonly property bool open: state === "requesting" || state === "waiting" || state === "sending"
                        MonzeroComponents.StandardButton {
                            objectName: "fundingFromAppButton"
                            small: true
                            visible: card.appCanPay && card.appWalletName !== ""
                            enabled: !parent.open && parent.amount !== ""
                            text: qsTr("Pay %1 %2 from Monzero Wallet").arg(parent.amount).arg(card.coin === "USDT-BSC" ? "USDT" : card.coin)
                            onClicked: card.payFromApp(parent.amount, fundingBox.account)
                        }
                        MonzeroComponents.StandardButton {
                            objectName: "fundingStartApp"
                            small: true
                            visible: !card.appCanPay
                            text: qsTr("Pay from Monzero Wallet")
                            onClicked: card.startApp()
                        }
                        MonzeroComponents.TextPlain { themeTransition: false; color: MonzeroComponents.Style.dimmedFontColor
                            objectName: "fundingFromAppText"
                            Layout.fillWidth: true; wrapMode: Text.Wrap; font.pixelSize: 12
                            text: {
                                var line = card.appPaymentLine(card.appPayment, fundingBox.account)
                                if (line !== "") return line
                                if (!card.appCanPay) return qsTr("Starts Monzero Wallet (the Wallets area) so you can pay from your own %1 wallet there.").arg(fundingBox.network)
                                if (card.appWalletName === "") return qsTr("Monzero Wallet has no %1 wallet yet: create or restore one in the Wallets area to pay from it.").arg(fundingBox.network)
                                return qsTr("From your wallet \"%1\". You confirm it in the Monzero Wallet window.").arg(card.appWalletName)
                            }
                        }
                    }
                }
            }
        }

        // Payout: after the trade, send what its account holds to the connected wallet
        RowLayout {
            objectName: "payoutRow"
            Layout.fillWidth: true
            visible: card.progress.finished === true && card.externalWallet !== "" && card.t.fromWallet !== true
            MonzeroComponents.StandardButton {
                objectName: "payoutButton"
                small: true
                enabled: card.t.busy !== true
                text: card.payoutWalletName !== "" ? qsTr("Send to Monzero Wallet \"%1\"").arg(card.payoutWalletName)
                      : qsTr("Send to your wallet (%1)").arg(card.externalWallet.slice(0, 6) + "…" + card.externalWallet.slice(-4))
                onClicked: card.payoutRequested()
            }
            MonzeroComponents.TextPlain { themeTransition: false; color: MonzeroComponents.Style.dimmedFontColor
                objectName: "payoutResult"
                Layout.fillWidth: true; wrapMode: Text.Wrap; font.pixelSize: 12
                text: {
                    var p = card.t.payout || ({})
                    if (p.tx) return qsTr("Sent %1 %2 · transaction %3").arg(card.atomic(p.amountWei, card.coinDecimals)).arg(card.coin).arg(String(p.tx).slice(0, 12) + "…")
                    if (p.sent === false) return qsTr("Nothing more to send (or a payment is still on its way).")
                    return qsTr("Sends the %1 in this trade's account to your own wallet, less the network fee.").arg(card.coin)
                }
            }
        }

        MonzeroComponents.TextPlain { themeTransition: false;
            visible: card.errorText !== ""
            Layout.fillWidth: true; wrapMode: Text.Wrap
            color: MonzeroComponents.Style.errorColor
            text: card.errorText
        }
    }
}
