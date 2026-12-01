// Copyright (c) 2026, The Monzero Project
// Distributed under the BSD 3-Clause license.
//
// The create/restore page's "Wallet name" field must stay usable next to a long wallet folder
// path (v1.3.12 squashed it to a few characters). Run from gui/:
//   QT_QPA_PLATFORM=offscreen qmltestrunner-qt5 -import fonts -input tests/qml/tst_WalletInputLayout.qml

import QtQuick 2.9
import QtTest 1.2
import "../../wizard"

Item {
    id: root
    width: 780; height: 300

    property var appWindow: app
    property var translationManager: translations
    property var walletManager: wm
    property var oshelper: osh
    property bool isIOS: false
    property string defaultAccountName: "tseed"

    QtObject {
        id: app
        property int walletMode: 2
        property bool themeTransition: false
        property string accountsDir: "/home/a-rather-long-user-name/projects/Monzero-App/build/desktop-review-1201/linux/home/Monzero/wallets"
    }
    QtObject { id: translations; property string emptyString: "" }
    QtObject {
        id: wm
        function walletExists(path) { return false }
        function localPathToUrl(p) { return "file://" + p }
        function urlToLocalPath(u) { return String(u).replace("file://", "") }
    }
    QtObject { id: osh; function isWritableDirectory(p) { return true } }

    WizardWalletInput { id: input; width: 780 }

    TestCase {
        name: "WalletInputLayout"
        when: windowShown

        function test_name_field_keeps_its_width_next_to_a_long_path() {
            waitForRendering(input)
            var name = input.walletName, loc = input.walletLocation
            verify(name.width >= 160, "name field is " + name.width + " px wide")
            verify(loc.width > name.width, "location still gets the larger share")
            // the two fields and the 20 px gap fill the row
            fuzzyCompare(name.width + loc.width + input.columnSpacing, input.width, 2)
        }

        function test_short_path_keeps_the_same_split() {
            var before = input.walletName.width
            app.accountsDir = "/w"
            input.walletLocation.text = "/w"
            waitForRendering(input)
            fuzzyCompare(input.walletName.width, before, 2)
        }

        function test_simple_mode_name_takes_the_row() {
            app.walletMode = 0
            waitForRendering(input)
            fuzzyCompare(input.walletName.width, input.width, 2)
            app.walletMode = 2
        }
    }
}
