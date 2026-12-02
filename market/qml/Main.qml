import QtQuick
import QtQuick.Controls

ApplicationWindow {
    id: win
    visible: true
    width: 360  // a phone is about 360 logical px wide; everything below lays out to that
    height: 720
    title: qsTr("Market")
    color: Colors.background
    palette.window: Colors.background
    palette.windowText: Colors.text
    palette.text: Colors.text
    palette.base: Colors.card
    palette.button: Colors.card
    palette.buttonText: Colors.text
    palette.highlight: Colors.accent
    palette.placeholderText: Colors.muted

    // Everything the market does goes through this: it runs revive-market and revive-android.
    MarketBackend {
        id: market
    }

    Component {
        id: appPageComponent
        AppPage {
            backend: market
            onBack: stack.pop()
        }
    }

    Component {
        id: trustPageComponent
        TrustPage {
            backend: market
            onBack: stack.pop()
        }
    }

    StackView {
        id: stack
        anchors.fill: parent
        initialItem: SearchPage {
            backend: market
            onOpenApp: (appId, pubkey) => {
                market.loadApp(appId, pubkey)
                stack.push(appPageComponent, {"appId": appId, "pubkey": pubkey})
            }
            onOpenTrust: stack.push(trustPageComponent)
        }
    }
}
