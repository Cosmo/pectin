pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "controls"

ColumnLayout {
    id: steps
    enum Step { Device, System, Output, Customise, Confirm, Building, Done }
    required property int step
    required property bool bootBuild
    required property bool canCustomise
    required property bool tool
    required property Customisation custom
    signal requested(int target, bool remote)

    Layout.minimumWidth: 160
    Layout.maximumWidth: 160
    Layout.fillHeight: true
    spacing: 4
    LabelText {
        text: qsTr("Setup steps")
        color: Style.raspberryRed
        font.weight: Font.Bold
        font.pixelSize: 16
        Layout.bottomMargin: 8
    }
    Repeater {
        model: [qsTr("Device"), qsTr("OS"), qsTr("Output"), qsTr("Customisation"),
                qsTr("Review"), qsTr("Build"), qsTr("Done")]
        delegate: ColumnLayout {
            id: nav
            required property int index
            required property string modelData
            readonly property bool active: index === steps.step
            readonly property bool past: index < steps.step && (!steps.tool || steps.step < Steps.Building)
            visible: (!steps.bootBuild || index >= Steps.Output) && (index !== Steps.Customise || steps.canCustomise)
            Layout.fillWidth: true
            spacing: 0
            AbstractButton {
                id: entry
                objectName: "step" + nav.index
                Layout.fillWidth: true
                Layout.preferredHeight: 40
                enabled: nav.past && steps.step < Steps.Building
                Accessible.name: nav.modelData
                Accessible.selected: nav.active
                leftPadding: 10
                background: Rectangle {
                    radius: 4
                    color: nav.active ? Style.raspberryRed : entry.enabled && (entry.hovered || entry.activeFocus) ? Style.tint : "transparent"
                }
                contentItem: LabelText {
                    text: nav.modelData
                    color: nav.active ? "white" : nav.past ? Style.raspberryRed : "#737b89"
                }
                Keys.onReturnPressed: clicked()
                onClicked: steps.requested(nav.index, false)
            }
            Repeater {
                model: nav.index === Steps.Customise && steps.step >= Steps.Output &&
                       steps.step <= Steps.Confirm ? [qsTr("User"), qsTr("Remote access")] : []
                delegate: AbstractButton {
                    id: sub
                    required property int index
                    required property string modelData
                    readonly property bool selected: nav.active && index === Number(steps.custom.remote)
                    readonly property bool configured: index === 0 ? !!steps.custom.loginName && steps.custom.ready : steps.custom.remoteLogin
                    objectName: index === 0 ? "userStep" : "remoteStep"
                    Layout.fillWidth: true
                    Layout.preferredHeight: 30
                    leftPadding: 15
                    enabled: !selected && steps.step >= Steps.Customise && (!index || steps.custom.ready)
                    Accessible.name: modelData
                    Accessible.selected: selected
                    background: Rectangle {
                        radius: 4
                        color: sub.enabled && (sub.hovered || sub.activeFocus) ? Style.tint : "transparent"
                    }
                    contentItem: LabelText {
                        text: sub.modelData
                        font.pixelSize: 13
                        font.underline: sub.selected
                        font.bold: sub.configured && !sub.selected
                        color: sub.configured && !sub.selected ? Style.raspberryRed : Style.muted
                    }
                    Keys.onReturnPressed: clicked()
                    onClicked: steps.requested(Steps.Customise, index === 1)
                }
            }
        }
    }
    Item { Layout.fillHeight: true }
}
