pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts
import QtQuick.Controls
import "controls"

ColumnLayout {
    id: review
    required property var plan
    required property var info
    spacing: 8
    LabelText { text: qsTr("Review"); font.pixelSize: 23; font.weight: Font.Bold }
    LabelText {
        Layout.fillWidth: true
        wrapMode: Text.Wrap
        color: Style.muted
        text: review.info.brew ? qsTr("Raspberry Pi 5   ·   Setup may install formulas in /opt/homebrew.")
                               : qsTr("Raspberry Pi 5")
    }
    Repeater {
        model: [
            [qsTr("Build type"), review.plan.image ? qsTr("Disk image") : qsTr("Pi update")],
            [qsTr("Source"), review.plan.source || qsTr("Local checkout")],
            ["macOS", "27.2.1   ·   " + review.info.build],
            ...(review.plan.image ? [] : [[qsTr("Required build"), "53baed0"]]),
            ["IPSW", review.plan.ipsw || ""],
            [qsTr("File name"), review.plan.file || ""],
            [qsTr("Folder"), review.plan.folder || ""]
        ]
        ColumnLayout {
            required property var modelData
            required property int index
            Layout.fillWidth: true
            spacing: 7
            RowLayout {
                spacing: 14
                LabelText { text: modelData[0]; Layout.preferredWidth: 102; color: Style.muted }
                ColumnLayout {
                    Layout.fillWidth: true
                    Layout.minimumWidth: 1
                    spacing: 4
                    LabelText {
                        objectName: index === 1 ? "reviewSource" : ""
                        text: modelData[1]
                        font.weight: Font.DemiBold
                        Layout.fillWidth: true
                        wrapMode: Text.Wrap
                        maximumLineCount: index === 1 ? 1 : 2
                        elide: Text.ElideMiddle
                        MouseArea {
                            id: hover
                            anchors.fill: parent
                            hoverEnabled: true
                            acceptedButtons: Qt.NoButton
                        }
                        readonly property bool local: index === 1 && !review.plan.commit
                        ToolTip.visible: (truncated || local) && hover.containsMouse
                        ToolTip.text: local ? review.info.repository : text
                    }
                    LabelText {
                        objectName: index === 1 ? "reviewCommit" : ""
                        visible: index === 1 && !!review.plan.commit
                        text: review.plan.commit || ""
                        font.family: Qt.platform.os === "windows" ? "Consolas" : "monospace"
                        color: Style.muted
                        font.pixelSize: 14
                        Layout.fillWidth: true
                        wrapMode: Text.WrapAnywhere
                    }
                }
            }
            Rectangle { color: Style.line; Layout.fillWidth: true; implicitHeight: 1 }
        }
    }
    LabelText {
        Layout.fillWidth: true
        wrapMode: Text.Wrap
        font.pixelSize: 14
        visible: !!review.plan.commit
        color: Style.raspberryRed
        text: qsTr("Build only a commit you trust.")
    }
    LabelText {
        visible: !!review.plan.replace
        Layout.fillWidth: true
        wrapMode: Text.Wrap
        text: qsTr("The previous image will be replaced after verification.")
        color: Style.raspberryRed
    }
    Item { Layout.fillHeight: true }
}
