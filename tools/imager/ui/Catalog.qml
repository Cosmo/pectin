pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "controls"

ColumnLayout {
    id: page
    required property bool devices
    property bool chosen: false
    property var icons: ({})
    signal next()
    spacing: 12
    readonly property var boards: [
        ["Raspberry Pi 5", "Raspberry Pi 5, 500 / 500+, and Compute Module 5", "5"],
        ["Raspberry Pi 4", "Raspberry Pi 4 Model B, 400, and Compute Module 4 / 4S", "4"],
        ["Raspberry Pi 3", "Raspberry Pi 3 Model A+ / B / B+ and Compute Module 3 / 3+", "3"]
    ]
    readonly property var systems: [
        ["macOS 27.2.1", "Golden Gate  ·  26B131", "27"],
        ["macOS 28", "", "generic"],
        ["macOS 27", qsTr("Other builds"), "27"],
        ["macOS 26", "Tahoe", "26"],
        ["macOS 15", "Sequoia", "15"],
        ["macOS 14", "Sonoma", "14"]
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
            artwork: page.devices ? "assets/RPi_" + modelData[2] + ".png" :
                     page.icons[modelData[2]] || "assets/system.svg"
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
