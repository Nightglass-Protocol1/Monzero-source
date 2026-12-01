/**
 * Formats a date.
 * @param {date} date - toggle decorations
 * @param {params} params - 
 */
function formatDate( date, params ) {
    var options = {
        weekday: "short",
        year: "numeric",
        month: "long",
        day: "numeric",
        hour: "2-digit",
        minute: "2-digit",
        timeZone: "UTC",
        timeZoneName: "short",
    };

    options = [options, params].reduce(function (r, o) {
        Object.keys(o).forEach(function (k) { r[k] = o[k]; });
        return r;
    }, {});

    // https://developer.mozilla.org/en-US/docs/Web/JavaScript/Reference/Global_Objects/Date/toLocaleString
    return new Date( date ).toLocaleString( 'en-US', options );
}

function isNumeric(n) {
  return !isNaN(parseFloat(n)) && isFinite(n);
}

function showSeedPage() {
    // Shows `Settings->Seed & keys`. Prompts a password dialog.
    passwordDialog.onAcceptedCallback = function() {
        if(walletPassword === passwordDialog.password){
            if(currentWallet.seedLanguage == "") {
                console.log("No seed language set. Using English as default");
                currentWallet.setSeedLanguage("English");
            }
            // Load keys page
            appWindow.showPageRequest("Keys");
        } else {
            passwordDialog.showError(qsTr("Wrong password"));
        }
    }
    passwordDialog.onRejectedCallback = function() {
        leftPanel.selectItem(middlePanel.state);
    }
    passwordDialog.open();
    updateBalance();
}

function ago(epoch) {
    // Returns '<delta> [seconds|minutes|hours|days] ago' string given an epoch

    var now = new Date().getTime() / 1000;
    var delta = Math.max(now - epoch, 0);

    if(delta < 60)
        return qsTr("%n second(s) ago", "0", Math.floor(delta))
    else if (delta < 3600)
        return qsTr("%n minute(s) ago", "0", Math.floor(delta / 60))
    else if (delta < 86400)
        return qsTr("%n hour(s) ago", "0", Math.floor(delta / 3600))
    else
        return qsTr("%n day(s) ago", "0", Math.floor(delta / 86400))
}

function netTypeToString(){
    // 0: mainnet, 1: testnet, 2: stagenet
    var nettype = appWindow.persistentSettings.nettype;
    return nettype == 1 ? qsTr("Testnet") : nettype == 2 ? qsTr("Stagenet") : qsTr("Mainnet");
}

function epoch(){
    return Math.floor((new Date).getTime()/1000);
}

function roundDownToNearestThousand(_num){
    return Math.floor(_num/1000.0)*1000
}

function qmlEach(item, properties, ignoredObjectNames, arr){
    // Traverse QML object tree and return components that match
    // via property names. Similar to jQuery("myclass").each(...
    // item: root QML object
    // properties: list of strings
    // ignoredObjectNames: list of strings
    if(typeof(arr) == 'undefined') arr = [];
    if(item.hasOwnProperty('data') && item['data'].length > 0){
        for(var i = 0; i < item['data'].length; i += 1){
            arr = qmlEach(item['data'][i], properties, ignoredObjectNames, arr);
        }
    }

    // ignore QML objects on .objectName
    for(var a = 0; a < ignoredObjectNames.length; a += 1){
        if(item.objectName === ignoredObjectNames[a]){
            return arr;
        }
    }

    for(var u = 0; u < properties.length; u += 1){
        if(item.hasOwnProperty(properties[u])) arr.push(item);
        else break;
    }

    return arr;
}

function capitalize(s){
    if (typeof s !== 'string') return ''
    return s.charAt(0).toUpperCase() + s.slice(1)
}

function removeTrailingZeros(value) {
    return (value + '').replace(/(\.\d*?)0+$/, '$1').replace(/\.$/, '');
}

function parseDateStringOrRestoreHeightAsInteger(value) {
    // Parse date string or restore height as integer
    var restoreHeight = 0;
    if (value.indexOf('-') === 4 && value.length === 10) {
        restoreHeight = Wizard.getApproximateBlockchainHeight(value, Utils.netTypeToString());
    } else if (parseInt(value.substring(0, 4)) >= 2014 && parseInt(value.substring(0, 4)) <= 2099 && value.length === 8) {
        // Correct date typed in a wrong format (20201225 instead of 2020-12-25)
        var restoreHeightHyphenated = value.substring(0, 4) + "-" + value.substring(4, 6) + "-" + value.substring(6, 8);
        restoreHeight = Wizard.getApproximateBlockchainHeight(restoreHeightHyphenated, Utils.netTypeToString());
    } else {
        restoreHeight = parseInt(value);
    }
    return restoreHeight;
}

function htmlEscape(s) {
    if (s === null || s === undefined)
        return "";
    return String(s)
        .replace(/&/g, "&amp;")
        .replace(/</g, "&lt;")
        .replace(/>/g, "&gt;")
        .replace(/"/g, "&quot;");
}

// XMZ has 11 decimal places (core cryptonote_config.h CRYPTONOTE_DISPLAY_DECIMAL_POINT).
var XMZ_DECIMALS = 11;

// The amount text for a payment request (monzero: URI / QR). WalletManager.make_uri parses the
// amount as XMZ text itself, so it must get the typed XMZ, never atoms. Returns "" (no amount)
// for anything that is not a plain XMZ amount with at most 11 decimals.
function uriAmountText(text) {
    var t = String(text === undefined || text === null ? "" : text).trim().replace(",", ".");
    if (t.indexOf(".") === 0)
        t = "0" + t;
    var m = /^(\d{1,9})(?:\.(\d{1,11}))?$/.exec(t);
    return m ? t : "";
}

// XMZ for a fiat amount at a price in fiat per XMZ, as text with 11 decimals at most (the wallet
// cannot parse a 12th), trailing zeros removed. "" when the price or amount is not usable.
function xmzForFiat(fiatAmount, price) {
    var a = Number(fiatAmount), p = Number(price);
    if (!isFinite(a) || a < 0 || !isFinite(p) || p <= 0)
        return "";
    return removeTrailingZeros((a / p).toFixed(XMZ_DECIMALS));
}

// The XMZ price from monzero.org/markets/xmz.php ({pair: "XMZ/USDT", last, stale, ...}, the last
// NoirTrade trade in USDT). Returns {price} or {error}. Out-of-date or odd figures are refused, so
// the wallet shows "?.??" rather than an old or wrong value.
function xmzPriceFromMarkets(resp) {
    if (!resp || typeof resp !== "object")
        return { error: "no data" };
    if (resp.error)
        return { error: String(resp.error) };
    if (resp.pair !== "XMZ/USDT")
        return { error: "unexpected pair " + resp.pair };
    if (resp.stale === true)
        return { error: "price is out of date" };
    var last = Number(resp.last);
    if (typeof resp.last !== "number" || !isFinite(last) || last <= 0)
        return { error: "no last price" };
    return { price: last };
}

// How Monzero addresses start on each network (core cryptonote_config.h base58 prefixes):
// mainnet 86/87/88 -> F; testnet 111/112/113 -> K (a few subaddresses L); stagenet 131 -> Nu,
// integrated 132 -> P5, subaddress 133 -> PF. nettype: 0 mainnet, 1 testnet, 2 stagenet.
function addressStartHint(nettype) {
    var n = Number(nettype);
    return n === 1 ? "K.." : n === 2 ? "Nu.. / P.." : "F..";
}

// How many wallet refreshes in a row finished with the wallet behind a synced node and no
// higher than after the refresh before (lastHeight, -1 for none). wallet2 refreshes until it has
// every block, so that only happens when the node does not give it blocks (another network's
// node, a Monero node, get_blocks failing). Returns the new count.
function stalledRefreshCount(count, daemonSynced, walletSynced, lastHeight, height) {
    if (daemonSynced && !walletSynced && lastHeight >= 0 && height <= lastHeight)
        return count + 1;
    return 0;
}
