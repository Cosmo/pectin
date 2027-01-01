pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "controls"

Item {
    id: home
    signal create()
    signal updateDrive()
    signal flash()
    signal settings()
    ColumnLayout {
        width: Math.min(474, parent.width - 64)
        anchors.centerIn: parent
        anchors.verticalCenterOffset: -12
        spacing: 12
        Image {
            Layout.alignment: Qt.AlignHCenter
            source: "../../../assets/pectin-black.svg"
            sourceSize.width: 320
            Layout.preferredWidth: 158
            Layout.preferredHeight: 60
            fillMode: Image.PreserveAspectFit
        }
        LabelText {
            text: "IMAGER"
            font.letterSpacing: 5
            font.pixelSize: 12
            font.weight: Font.DemiBold
            color: Style.muted
            Layout.alignment: Qt.AlignHCenter
            Layout.bottomMargin: 24
        }
        Repeater {
            model: [qsTr("Create a disk image"), qsTr("Update a drive")]
            delegate: AbstractButton {
                id: choice
                required property int index
                required property string modelData
                objectName: index ? "startUpdate" : "startImage"
                Accessible.name: modelData
                Layout.fillWidth: true
                Layout.preferredHeight: 82
                leftPadding: 18
                rightPadding: 22
                enabled: !index || Qt.platform.os === "windows" || Qt.platform.os === "linux"
                opacity: enabled ? 1 : 0.55
                onClicked: index ? home.updateDrive() : home.create()
                background: Rectangle {
                    radius: 10
                    color: choice.down || choice.hovered ? Style.tint : "white"
                    border.color: choice.hovered || choice.visualFocus ? Style.raspberryRed : Style.line
                    border.width: choice.visualFocus ? 2 : 1
                }
                contentItem: RowLayout {
                    spacing: 16
                    Rectangle {
                        implicitWidth: 46; implicitHeight: 46; radius: 10
                        color: Style.tint
                        Image {
                            anchors.centerIn: parent
                            source: choice.index ? "assets/upgrade.svg" : "assets/create.svg"
                            sourceSize: Qt.size(28, 28)
                        }
                    }
                    LabelText { Layout.fillWidth: true; text: choice.modelData; font.pixelSize: 18; font.weight: Font.DemiBold }
                    LabelText { text: "›"; font.pixelSize: 28; color: Style.raspberryRed }
                }
            }
        }
        ImButton {
            objectName: "startFlash"
            Layout.alignment: Qt.AlignHCenter
            Layout.topMargin: 10
            text: qsTr("FLASH EXISTING IMAGE")
            onClicked: home.flash()
        }
    }
    ImButton {
        anchors.left: parent.left
        anchors.bottom: parent.bottom
        anchors.margins: 22
        objectName: "homeSettings"
        text: qsTr("APP OPTIONS")
        onClicked: home.settings()
    }
}
