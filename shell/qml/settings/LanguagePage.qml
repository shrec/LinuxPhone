import QtQuick
import Revive.Shell
import Revive.System

// Settings > Language: one row per UI language (LanguageModel.languages); a tap switches at once, no
// restart. The names are each language in its own script, so they are never translated.
Item {
    id: page

    function languageName(code) {
        switch (code) {
        case "en": return "English"
        case "ka": return "ქართული"
        }
        return code
    }

    ListView {
        anchors.fill: parent
        clip: true
        boundsBehavior: Flickable.StopAtBounds
        model: LanguageModel.languages

        delegate: Item {
            id: row
            required property string modelData
            readonly property bool current: LanguageModel.current === modelData

            width: ListView.view.width
            height: 52

            Text {
                anchors { left: parent.left; leftMargin: 12; right: mark.left; rightMargin: 8; verticalCenter: parent.verticalCenter }
                elide: Text.ElideRight
                text: page.languageName(row.modelData)
                color: row.current ? Theme.accent : Theme.text
                font { family: Theme.mono; pixelSize: 15; bold: row.current }
            }
            Text {
                id: mark
                anchors { right: parent.right; rightMargin: 16; verticalCenter: parent.verticalCenter }
                visible: row.current
                text: "*"; color: Theme.accent
                font { family: Theme.mono; pixelSize: 18; bold: true }
            }
            Rectangle {
                anchors { left: parent.left; right: parent.right; bottom: parent.bottom }
                height: 1; color: Theme.dim; opacity: 0.25
            }
            TapHandler {
                onTapped: if (!row.current) LanguageModel.setLanguage(row.modelData)
            }
        }
    }
}
