pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "controls"

ColumnLayout {
    id: page
    required property bool devices
    property bool chosen: false
    signal next()
    spacing: 12
    readonly property var boards: [
        ["Raspberry Pi 5", "Raspberry Pi 5, 500 / 500+ and Compute Module 5"],
        ["Raspberry Pi 4", "Raspberry Pi 4 Model B, 400 and Compute Module 4 / 4S"],
        ["Raspberry Pi 3", "Raspberry Pi 3 Model A+ / B / B+ and Compute Module 3 / 3+"]
    ]
    readonly property var systems: [
        ["macOS 27.2.1", "26B131"],
        ["macOS 28", ""],
        ["macOS 27", qsTr("Other builds")],
        ["macOS 26", "Tahoe"],
        ["macOS 15", "Sequoia"],
        ["macOS 14", "Sonoma"]
    ]

    LabelText {
        Layout.fillWidth: true
        text: page.devices ? qsTr("Select your Raspberry Pi device") : qsTr("Choose operating system")
        font.pixelSize: 23
        font.weight: Font.Bold
    }
    ListView {
        id: catalogue
        Layout.fillWidth: true
        Layout.fillHeight: true
        clip: true
        boundsBehavior: Flickable.StopAtBounds
        model: page.devices ? page.boards : page.systems
        ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }
        delegate: ChoiceRow {
            required property int index
            required property var modelData
            objectName: (page.devices ? "board" : "os") + index
            width: catalogue.width - 12
            artwork: page.devices ? "assets/board.svg" : "assets/system.svg"
            enabled: index === 0
            selected: page.chosen && enabled
            text: modelData[0]
            detail: modelData[1]
            onClicked: {
                page.chosen = true
                page.next()
            }
        }
    }
}
