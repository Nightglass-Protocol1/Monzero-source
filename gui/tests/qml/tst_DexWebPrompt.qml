import QtQuick 2.9
import QtTest 1.2
import "../../components" as Components

// The wallet's two questions when the DEX web page is in use: accept the page's connection
// (with the code the page shows), and approve a trade from the terms the wallet holds.
TestCase {
    id: test
    name: "DexWebPrompt"
    function releaseFocus() {}
    when: windowShown
    visible: true
    width: 1000
    height: 800
    property QtObject windowSettings: QtObject { id: appWindow; property bool themeTransition: false
        property var currentWallet: QtObject { function address(a, b) { return "FXmain" } } }
    property QtObject panel: QtObject { id: middlePanel; property string state: ""; property var filled: []
        property var transferView: QtObject { function sendTo(address, paymentId, description, amount) { middlePanel.filled = [address, amount] } } }
    property QtObject translations: QtObject { id: translationManager; property string emptyString: "" }
    property QtObject web: QtObject {
        property var pairRequest: ({})
        property var connection: ({})
        property bool keysWanted: false
        signal xmzAddRequested(string xmz)
        signal xmzReturnRequested()
        function dismissKeys() { keysWanted = false }
        property string accepted: ""
        property string refused: ""
        function acceptPairing(id) { accepted = id; pairRequest = ({}); connection = { origin: "https://monzero.org", account: "0xaD13C3F11Dd4FeE608e6764ac3e48b03952E630b" }; return true }
        function refusePairing(id) { refused = id; pairRequest = ({}) }
    }
    property QtObject dex: QtObject {
        property var evmTradeStatus: ({})
        property var dexWalletStatus: ({ state: "ready", unlocked: "40", address: "FXtrading", keysExist: false, keysReady: false })
        property string password: ""
        property string returnedTo: "none"
        function setUpTradingKeys(p) { password = p; return true }
        function sendFromDexWallet(address, amount) { returnedTo = address; return true }
        function with_(key, value) { var w = {}; for (var k in dexWalletStatus) w[k] = dexWalletStatus[k]; w[key] = value; dexWalletStatus = w }
        function setXmzHomeAddress(address) { with_("homeAddress", address); return true }
        property bool returnStarts: true
        function returnXmzHome(amount) { if (!returnStarts) return false; returnedTo = dexWalletStatus.homeAddress || "none"; with_("lastSend", { id: "s" + Date.now(), state: "sending", to: returnedTo }); return true }
        property string approved: ""
        function approveEvmTrade(commitment) { approved = commitment; return true }
        property int abandoned: 0
        function abandonEvmTrade() { abandoned++; evmTradeStatus = ({}); return true }
        property var directMarketStatus: ({ configured: true, mine: [] })
        property var directApproved: []
        function approveDirectTrade(folder, commitment) { directApproved = [folder, commitment]; return true }
    }
    Components.DexWebPrompt { id: prompt; dex: test.dex; web: test.web }

    function named(name) { var o = findChild(prompt, name); return o }
    function popup(name) { for (var i = 0; i < prompt.resources.length; ++i) if (prompt.resources[i].objectName === name) return prompt.resources[i]; return null }
    function inside(item, name) { return findChild(item, name) }

    function test_1_connection_is_accepted_in_the_wallet() {
        var dialog = popup("dexWebPairDialog")
        verify(dialog); verify(!dialog.opened)
        web.pairRequest = { id: "req1", origin: "https://monzero.org", account: "0xaD13C3F11Dd4FeE608e6764ac3e48b03952E630b", code: "571016" }
        tryVerify(function () { return dialog.opened })
        compare(inside(dialog.contentItem, "dexWebPairCode").text, "571016")
        mouseClick(inside(dialog.contentItem, "dexWebPairAccept"))
        compare(web.accepted, "req1")
        tryVerify(function () { return !dialog.opened })
    }
    function test_2_refusing_closes_the_request() {
        var dialog = popup("dexWebPairDialog")
        web.pairRequest = { id: "req2", origin: "https://monzero.org", account: "0xaD13C3F11Dd4FeE608e6764ac3e48b03952E630b", code: "000123" }
        tryVerify(function () { return dialog.opened })
        mouseClick(inside(dialog.contentItem, "dexWebPairRefuse"))
        compare(web.refused, "req2")
        tryVerify(function () { return !dialog.opened })
    }
    function test_3_trade_terms_come_from_the_wallet_and_approval_is_here() {
        var dialog = popup("dexWebApproveDialog")
        verify(!dialog.opened)
        dex.evmTradeStatus = { awaitingApproval: true, commitment: "0xabc", snapshot: { role: "owner", offer: { chainId: 56, value: "5000000000000000", xmzAmount: "300000000000000" } } }
        tryVerify(function () { return dialog.opened })
        var terms = inside(dialog.contentItem, "dexWebApproveTerms").text
        verify(terms.indexOf("You pay 0.005 BNB") === 0, terms)
        verify(terms.indexOf("You receive 3000 XMZ") > 0, terms)
        mouseClick(inside(dialog.contentItem, "dexWebApprove"))
        compare(dex.approved, "0xabc")
        dex.evmTradeStatus = { awaitingApproval: false, commitment: "0xabc" }
        tryVerify(function () { return !dialog.opened })
    }
    function test_4_seller_sees_the_xmz_as_what_it_pays() {
        var dialog = popup("dexWebApproveDialog")
        dex.evmTradeStatus = { awaitingApproval: true, commitment: "0xdef", snapshot: { role: "claimer", offer: { chainId: 1, value: "2000000000000000", xmzAmount: 5000000000000 } } }
        tryVerify(function () { return dialog.opened })
        var terms = inside(dialog.contentItem, "dexWebApproveTerms").text
        verify(terms.indexOf("You pay 50 XMZ") === 0, terms)
        verify(terms.indexOf("You receive 0.002 ETH") > 0, terms)
        mouseClick(inside(dialog.contentItem, "dexWebApproveLater"))
        tryVerify(function () { return !dialog.opened })
        compare(dex.approved, "0xabc")   // "Not now" approves nothing
        dex.evmTradeStatus = ({})
    }
    function test_5_no_trade_prompt_without_a_connected_page() {
        var dialog = popup("dexWebApproveDialog")
        web.connection = ({})
        dex.evmTradeStatus = { awaitingApproval: true, commitment: "0x999", snapshot: { role: "owner", offer: { chainId: 1, value: "1", xmzAmount: "1" } } }
        wait(200)
        verify(!dialog.opened)   // trades started in the app are approved on its DEX page
    }
    function test_6_password_is_asked_in_the_wallet_when_the_page_needs_the_keys() {
        var dialog = popup("dexWebKeysDialog")
        verify(!dialog.opened)
        web.keysWanted = true
        tryVerify(function () { return dialog.opened })
        compare(inside(dialog.contentItem, "dexWebKeysTitle").text, "Choose a trading password")
        inside(dialog.contentItem, "dexWebKeysPassword").text = "pw-1"
        verify(!inside(dialog.contentItem, "dexWebKeysGo").enabled)   // new keys: the password twice
        inside(dialog.contentItem, "dexWebKeysRepeat").text = "pw-1"
        mouseClick(inside(dialog.contentItem, "dexWebKeysGo"))
        compare(dex.password, "pw-1")
        dex.dexWalletStatus = { state: "ready", unlocked: "40", address: "FXtrading", keysExist: true, keysReady: true }
        tryVerify(function () { return !dialog.opened })
        web.keysWanted = false
    }
    function test_7_existing_keys_are_unlocked_with_one_password_and_can_be_put_off() {
        var dialog = popup("dexWebKeysDialog")
        dex.dexWalletStatus = { state: "ready", unlocked: "40", address: "FXtrading", keysExist: true, keysReady: false }
        web.keysWanted = true
        tryVerify(function () { return dialog.opened })
        compare(inside(dialog.contentItem, "dexWebKeysTitle").text, "Enter your trading password")
        verify(!inside(dialog.contentItem, "dexWebKeysRepeat").visible)
        mouseClick(inside(dialog.contentItem, "dexWebKeysLater"))
        tryVerify(function () { return !dialog.opened })
        compare(dex.password, "pw-1")
    }
    function test_8_adding_xmz_opens_the_send_page_filled_in() {
        web.xmzAddRequested("125.5")
        compare(middlePanel.state, "Transfer")
        compare(middlePanel.filled[0], "FXtrading")
        compare(middlePanel.filled[1], "125.5")
    }
    function returnDialog() { return popup("dexXmzReturnDialog") }
    function test_8b_with_wallet_keys_the_page_never_gets_a_password_dialog() {
        var dialog = popup("dexWebKeysDialog")
        var before = dex.dexWalletStatus
        dex.dexWalletStatus = { state: "ready", unlocked: "40", address: "FXtrading", keysExist: false, keysReady: false, keysFromWallet: true }
        web.keysWanted = true
        wait(50)
        verify(!dialog || !dialog.opened)
        web.keysWanted = false
        dex.dexWalletStatus = before
    }
    function test_9_moving_xmz_back_the_first_time_confirms_the_open_wallet_as_home() {
        var dialog = returnDialog()
        web.xmzReturnRequested()
        tryVerify(function () { return dialog.opened })
        compare(dex.returnedTo, "none")
        verify(inside(dialog.contentItem, "dexXmzReturnText").text.indexOf("40 XMZ") >= 0)
        verify(inside(dialog.contentItem, "dexXmzReturnText").text.indexOf("wallet open now") >= 0)
        compare(inside(dialog.contentItem, "dexXmzReturnAddress").text, "FXmain")
        mouseClick(inside(dialog.contentItem, "dexXmzReturnGo"))
        compare(dex.dexWalletStatus.homeAddress, "FXmain")
        compare(dex.returnedTo, "FXmain")
        // Not "sent" until the wallet answers
        verify(inside(dialog.contentItem, "dexXmzReturnResult").text.indexOf("Sending to") === 0)
        compare(findChild(dialog.contentItem, "dexXmzReturnTxid"), null)
        dex.with_("lastSend", { id: dex.dexWalletStatus.lastSend.id, state: "sent", to: "FXmain", txHashes: ["ab12cd"] })
        tryVerify(function () { return inside(dialog.contentItem, "dexXmzReturnResult").text.indexOf("Sent to FXmain") === 0 })
        compare(inside(dialog.contentItem, "dexXmzReturnTxid").text, "ab12cd")
        mouseClick(inside(dialog.contentItem, "dexXmzReturnClose"))
        tryVerify(function () { return !dialog.opened })
    }
    function test_9b_with_another_wallet_open_it_still_goes_home_and_says_so() {
        var dialog = returnDialog()
        dex.with_("homeAddress", "FXhome"); dex.returnedTo = "none"
        web.xmzReturnRequested()
        tryVerify(function () { return dialog.opened })
        compare(inside(dialog.contentItem, "dexXmzReturnAddress").text, "FXhome")
        verify(inside(dialog.contentItem, "dexXmzReturnOtherWallet").visible)
        mouseClick(inside(dialog.contentItem, "dexXmzReturnGo"))
        compare(dex.returnedTo, "FXhome")
        // A failure is reported as one: the XMZ stays in the trading wallet
        dex.with_("lastSend", { id: dex.dexWalletStatus.lastSend.id, state: "failed", to: "FXhome", error: "not enough unlocked money" })
        tryVerify(function () { return inside(dialog.contentItem, "dexXmzReturnResult").text.indexOf("Not sent: not enough unlocked money") === 0 })
        mouseClick(inside(dialog.contentItem, "dexXmzReturnClose"))
        tryVerify(function () { return !dialog.opened })
    }
    function test_9c_changing_home_needs_its_own_confirmation_and_a_refusal_sends_nothing() {
        var dialog = returnDialog()
        dex.with_("homeAddress", "FXhome"); dex.returnedTo = "none"
        web.xmzReturnRequested()
        tryVerify(function () { return dialog.opened })
        mouseClick(inside(dialog.contentItem, "dexXmzReturnChange"))
        compare(inside(dialog.contentItem, "dexXmzReturnAddress").text, "FXmain")
        compare(dex.dexWalletStatus.homeAddress, "FXhome")
        mouseClick(inside(dialog.contentItem, "dexXmzReturnChangeGo"))
        compare(dex.dexWalletStatus.homeAddress, "FXmain")
        compare(dex.returnedTo, "none")
        dex.returnStarts = false
        mouseClick(inside(dialog.contentItem, "dexXmzReturnGo"))
        verify(inside(dialog.contentItem, "dexXmzReturnResult").text.indexOf("Nothing was sent") >= 0)
        dex.returnStarts = true
        mouseClick(inside(dialog.contentItem, "dexXmzReturnClose"))
        tryVerify(function () { return !dialog.opened })
    }
    function test_a_running_trade_shows_a_status_line_in_the_wallet() {
        var bar = findChild(prompt, "dexWebTradeBar"), text = findChild(prompt, "dexWebTradeBarText")
        web.connection = { origin: "https://monzero.org", account: "0xaD13C3F11Dd4FeE608e6764ac3e48b03952E630b" }
        dex.evmTradeStatus = ({})
        verify(!bar.visible)
        dex.evmTradeStatus = { configured: true, snapshot: { role: "claimer", stage: "XmzLockSent", approved: true, done: false, progress: { xmzLock: { confirmations: 8, needed: 10 } } } }
        verify(bar.visible)
        verify(text.text.indexOf("step 2 of 4: locking your XMZ (8 of 10 confirmations)") > 0, text.text)
        dex.evmTradeStatus = { configured: true, snapshot: { role: "owner", stage: "Sweeping", approved: true, done: false, progress: { xmzSweep: { confirmations: 3, needed: 10 } } } }
        verify(text.text.indexOf("step 6 of 6: your XMZ is arriving (3 of 10 confirmations)") > 0, text.text)
        dex.evmTradeStatus = { configured: true, snapshot: { role: "owner", stage: "Done(Swapped)", approved: true, done: true } }
        verify(!bar.visible)
        dex.evmTradeStatus = { configured: true, snapshot: { role: "owner", stage: "Start", approved: false, done: false } }
        verify(!bar.visible)   // an old trade nobody approved is not "in progress"
        dex.evmTradeStatus = ({}); web.connection = ({})
    }
    function test_b_an_unapproved_trade_can_be_cancelled_from_the_prompt() {
        var dialog = popup("dexWebApproveDialog")
        web.connection = { origin: "https://monzero.org", account: "0xaD13C3F11Dd4FeE608e6764ac3e48b03952E630b" }
        dex.evmTradeStatus = { awaitingApproval: true, commitment: "0xc0c", snapshot: { role: "owner", stage: "Start", offer: { chainId: 56, value: "1", xmzAmount: "1" } } }
        tryVerify(function () { return dialog.opened })
        mouseClick(inside(dialog.contentItem, "dexWebApproveCancel"))
        compare(dex.abandoned, 1)
        tryVerify(function () { return !dialog.opened })
        compare(dex.approved, "0xabc")   // nothing was approved
        web.connection = ({})
    }
    function test_c_a_sol_trade_is_shown_in_sol_and_paid_to_the_solana_wallet() {
        var dialog = popup("dexWebApproveDialog")
        web.connection = { origin: "https://monzero.org", account: "", solAccount: "9idXkjjEeyu6nLrYSnCcX6PjmRemKQvuz7VwwwYMtihh" }
        dex.evmTradeStatus = { awaitingApproval: true, commitment: "0x501", snapshot: { role: "owner", offer: { chainId: 501000101, value: "250000000", xmzAmount: "300000000000000" } } }
        tryVerify(function () { return dialog.opened })
        var terms = inside(dialog.contentItem, "dexWebApproveTerms").text
        verify(terms.indexOf("You pay 0.25 SOL") === 0, terms)
        verify(terms.indexOf("You receive 3000 XMZ") > 0, terms)
        mouseClick(inside(dialog.contentItem, "dexWebApproveLater"))
        tryVerify(function () { return !dialog.opened })
        dex.evmTradeStatus = ({}); web.connection = ({})
        // The connection prompt names both of the user's wallets
        var pair = popup("dexWebPairDialog")
        web.pairRequest = { id: "req9", origin: "https://monzero.org", account: "0xaD13C3F11Dd4FeE608e6764ac3e48b03952E630b", solAccount: "9idXkjjEeyu6nLrYSnCcX6PjmRemKQvuz7VwwwYMtihh", code: "424242" }
        tryVerify(function () { return pair.opened })
        compare(prompt.accountsText(prompt.pairing), "ETH / BNB: 0xaD13C3F11Dd4FeE608e6764ac3e48b03952E630b\nSOL: 9idXkjjEeyu6nLrYSnCcX6PjmRemKQvuz7VwwwYMtihh")
        mouseClick(inside(pair.contentItem, "dexWebPairRefuse"))
        tryVerify(function () { return !pair.opened })
    }
    function test_9_a_direct_trade_is_approved_here_from_the_wallets_terms() {
        var dialog = popup("dexWebDirectDialog")
        web.connection = { origin: "https://monzero.org", account: "0xaD13C3F11Dd4FeE608e6764ac3e48b03952E630b", solAccount: "7xKXtg2CW87d97TXJSDpbD5jBkheTqA83TZRuJosgAsU" }
        verify(!dialog.opened)
        // The amounts the page might show are ignored: the terms are the wallet's own (SAMPLE values)
        dex.directMarketStatus = { configured: true, mine: [
            { folder: "/t/offer-1", kind: "offer", state: "agreed", trade: { approved: false, commitment: "0x111" } },
            { folder: "/t/take-1", kind: "take", state: "agreed", gives: { amount: "999", coin: "ETH" },
              trade: { approved: false, commitment: "0x222", gives: { chainId: 11155111, value: "20000000000000000" }, gets: { chainId: 501000102, value: "1500000000" } } } ] }
        tryVerify(function () { return dialog.opened })
        var terms = inside(dialog.contentItem, "dexWebDirectTerms").text
        verify(terms.indexOf("You pay 0.02 ETH") === 0, terms)
        verify(terms.indexOf("You receive 1.5 SOL") > 0, terms)
        mouseClick(inside(dialog.contentItem, "dexWebDirectApprove"))
        compare(JSON.stringify(dex.directApproved), JSON.stringify(["/t/take-1", "0x222"]))
        dex.directMarketStatus = { configured: true, mine: [] }
        tryVerify(function () { return !dialog.opened })
        // "Not now" approves nothing and does not ask again for the same terms
        dex.directApproved = []
        dex.directMarketStatus = { configured: true, mine: [{ folder: "/t/take-2", kind: "take", state: "agreed",
            trade: { approved: false, commitment: "0x333", gives: { chainId: 97, value: "1" }, gets: { chainId: 11155111, value: "1" } } }] }
        tryVerify(function () { return dialog.opened })
        mouseClick(inside(dialog.contentItem, "dexWebDirectLater"))
        tryVerify(function () { return !dialog.opened })
        compare(dex.directApproved.length, 0)
        dex.directMarketStatus = { configured: true, mine: [{ folder: "/t/take-2", kind: "take", state: "agreed",
            trade: { approved: false, commitment: "0x333", gives: { chainId: 97, value: "1" }, gets: { chainId: 11155111, value: "1" } } }] }
        wait(100)
        verify(!dialog.opened)
        dex.directMarketStatus = { configured: true, mine: [] }
        // USDT is shown as USDT with its own decimals (6 on Solana)
        dex.directMarketStatus = { configured: true, mine: [{ folder: "/t/take-3", kind: "take", state: "agreed",
            trade: { approved: false, commitment: "0x444", gives: { chainId: 501000101, coin: "USDT", decimals: 6, value: "25000000" }, gets: { chainId: 501000101, coin: "SOL", decimals: 9, value: "150000000" } } }] }
        tryVerify(function () { return dialog.opened })
        var t2 = inside(dialog.contentItem, "dexWebDirectTerms").text
        verify(t2.indexOf("You pay 25 USDT (Solana)") === 0, t2)
        verify(t2.indexOf("You receive 0.15 SOL") > 0, t2)
        dex.directMarketStatus = { configured: true, mine: [] }
        tryVerify(function () { return !dialog.opened })
    }
}
