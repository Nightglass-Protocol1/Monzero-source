.pragma library

function updateFromQrCode(address, payment_id, amount, tx_description, recipient_name, extra_parameters) {
    // Switch to recover from keys
    recoverFromSeedMode = false
    spendKeyLine.text = ""
    viewKeyLine.text = ""
    restoreHeight.text = ""

    if(typeof extra_parameters.secret_view_key != "undefined") {
        viewKeyLine.text = extra_parameters.secret_view_key
    }
    if(typeof extra_parameters.secret_spend_key != "undefined") {
        spendKeyLine.text = extra_parameters.secret_spend_key
    }
    if(typeof extra_parameters.restore_height != "undefined") {
        restoreHeight.text = extra_parameters.restore_height
    }
    addressLine.text = address

    cameraUi.qrcode_decoded.disconnect(updateFromQrCode)

    // Check if keys are correct
    checkNextButton();
}

function switchPage(next) {
    // Android focus workaround
    releaseFocus();

    // save settings for current page;
    if (next && typeof pages[currentPage].onPageClosed !== 'undefined') {
        if (pages[currentPage].onPageClosed(settings) !== true) {
            print ("Can't go to the next page");
            return;
        };

    }
    console.log("switchpage: currentPage: ", currentPage);

    // Update prev/next button positions for mobile/desktop
    prevButton.anchors.verticalCenter = wizard.verticalCenter
    nextButton.anchors.verticalCenter = wizard.verticalCenter

    if (currentPage > 0 || currentPage < pages.length - 1) {
        pages[currentPage].opacity = 0
        var step_value = next ? 1 : -1
        currentPage += step_value
        pages[currentPage].opacity = 1;

        var nextButtonVisible = currentPage > 1 && currentPage < pages.length - 1
        nextButton.visible = nextButtonVisible

        if (typeof pages[currentPage].onPageOpened !== 'undefined') {
            pages[currentPage].onPageOpened(settings,next)
        }
    }
}

function createWalletPath(isIOS, folder_path,account_name){
    // Store releative path on ios.
    if(isIOS)
        folder_path = "";

    return folder_path + "/" + account_name + "/" + account_name
}

function walletPathExists(accountsDir, directory, filename, isIOS, walletManager) {
    if(!filename || filename === "") return false;
    if(!directory || directory === "") return false;

    if (!directory.endsWith("/") && !directory.endsWith("\\"))
        directory += "/"

    if(isIOS)
        var path = accountsDir + filename;
    else
        var path = directory + filename + "/" + filename;

    if (walletManager.walletExists(path))
        return true;
    return false;
}

function unusedWalletName(directory, filename, walletManager) {
    for (var i = 0; i < 100; i++) {
        var walletName = filename + (i > 0 ? "_" + i : "");
        if (!walletManager.walletExists(directory + "/" + walletName + "/" + walletName)) {
            return walletName;
        }
    }

    return filename;
}

function isAscii(str){
    for (var i = 0; i < str.length; i++) {
        if (str.charCodeAt(i) > 127)
            return false;
    }
    return true;
}

function tr(text) {
    return qsTr(text) + translationManager.emptyString
}

function usefulName(path) {
    // arbitrary "short enough" limit
    if (path.length < 32)
        return path
    return path.replace(/.*[\/\\]/, '').replace(/\.keys$/, '')
}

function checkSeed(seed) {
    console.log("Checking seed")
    var wordsArray = seed.split(/\s+/);
    return wordsArray.length === 25 || wordsArray.length === 24
}

function restoreWalletCheckViewSpendAddress(walletmanager, nettype, viewkey, spendkey, addressline){
    var results = [];
    // addressOK
    results[0] = walletmanager.addressValid(addressline, nettype);
    // viewKeyOK
    results[1] = walletmanager.keyValid(viewkey, addressline, true, nettype);
    // spendKeyOK, Spendkey is optional
    results[2] = walletmanager.keyValid(spendkey, addressline, false, nettype);
    return results;
}

// Monzero main network: first block of each month (read from a synced node on 2026-11-30:
// 2026-09-01 = 1043, 2026-10-01 = 1917, 2026-11-01 = 20646), rounded DOWN. Newest first.
// A restore height above the real one hides funds (the wallet never scans the blocks that pay it
// and shows a balance of 0); one below only costs scanning time. Genesis was 2026-08-25.
var monzeroMonthStarts = [["2026-11-01", 20500], ["2026-10-01", 1800], ["2026-09-01", 900]];
// Blocks per day assumed after the newest entry: half the 720/day target, so the estimate stays
// below the chain through slow periods (the first weeks made far fewer than 720 a day).
var monzeroBlocksPerDayAfterTable = 360;
// Days subtracted from the date the user typed (people misremember dates, clocks are off).
var monzeroRestoreMarginDays = 7;

function utcSeconds(_date) {
    var m = /^(\d{4})-(\d{2})-(\d{2})$/.exec(String(_date).trim());
    if (m)
        return Math.floor(Date.UTC(parseInt(m[1], 10), parseInt(m[2], 10) - 1, parseInt(m[3], 10)) / 1000);
    return Math.floor(new Date(_date) / 1000);
}

//usage: getApproximateBlockchainHeight("2026-11-11", "Mainnet")
//returns a Monzero block height safely BEFORE the requested date (never above the real one).
//The Monero GUI's version (Monero's 2014 genesis, v2 fork at block 1009827) returned about 3.7 million
//for any 2026 date: far above the Monzero chain, so a wallet restored "from a date" showed 0 for ever.
function getApproximateBlockchainHeight(_date, _nettype){
    // test and stage networks are private chains that get restarted: always scan them in full
    if (_nettype !== "Mainnet")
        return 0;
    var requestedTime = utcSeconds(_date);
    if (isNaN(requestedTime))
        return 0;
    requestedTime -= monzeroRestoreMarginDays * 86400;
    var newest = monzeroMonthStarts[0];
    var newestTime = utcSeconds(newest[0]);
    if (requestedTime >= newestTime)
        return newest[1] + Math.floor((requestedTime - newestTime) / 86400) * monzeroBlocksPerDayAfterTable;
    for (var i = 1; i < monzeroMonthStarts.length; i++) {
        if (requestedTime >= utcSeconds(monzeroMonthStarts[i][0]))
            return monzeroMonthStarts[i][1];
    }
    return 0;
}
