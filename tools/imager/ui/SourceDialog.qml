pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "controls"

Dialog {
    id: dialog
    objectName: "sourceDialog"
    required property var backend
    required property var current
    required property var info
    property var preview: ({})
    property string problem: ""
    property bool busy: false
    signal selected(var revision)

    anchors.centerIn: parent
    width: Math.min(parent.width - 48, 668)
    modal: true
    focus: true
    padding: 26
    closePolicy: busy ? Popup.NoAutoClose : Popup.CloseOnEscape
    background: Rectangle { color: "white"; radius: 15 }

    function invalidate() {
        preview = ({})
        problem = ""
        trust.checked = false
    }
    onOpened: {
        invalidate()
        link.text = current.url || ""
        ref.clear()
        link.forceActiveFocus()
        link.selectAll()
    }
    Connections {
        target: dialog.backend
        function onSourcePreview(result, message) {
            dialog.preview = result
            dialog.problem = message
            dialog.busy = false
        }
    }
    contentItem: ColumnLayout {
        spacing: 13
        RowLayout {
            Layout.fillWidth: true
            LabelText { text: qsTr("Pectin source"); font.pixelSize: 24; font.weight: Font.Bold }
            Item { Layout.fillWidth: true }
            LabelText { text: "macOS   " + dialog.info.build; color: Style.muted; font.pixelSize: 14 }
        }
        LabelText {
            Layout.fillWidth: true
            wrapMode: Text.Wrap
            color: Style.muted
            text: qsTr("Use a public GitHub link or a Cosmo/pectin commit.")
        }
        ColumnLayout {
            Layout.fillWidth: true
            spacing: 7
            LabelText { text: qsTr("GitHub link or commit"); font.weight: Font.DemiBold }
            ImTextField {
                id: link
                objectName: "sourceLink"
                Layout.fillWidth: true
                placeholderText: "https://github.com/owner/pectin/pull/123"
                enabled: !dialog.busy
                maximumLength: 1024
                onTextChanged: dialog.invalidate()
            }
            LabelText {
                text: qsTr("Branch or commit (optional)")
                font.weight: Font.DemiBold
                Layout.topMargin: 4
            }
            ImTextField {
                id: ref
                objectName: "sourceRef"
                Layout.fillWidth: true
                placeholderText: qsTr("Leave blank to use the linked revision")
                enabled: !dialog.busy
                maximumLength: 200
                onTextChanged: dialog.invalidate()
            }
        }
        Rectangle {
            visible: !!dialog.preview.commit
            Layout.fillWidth: true
            implicitHeight: commitBox.implicitHeight + 24
            radius: 9
            color: "#f2f6f8"
            ColumnLayout {
                id: commitBox
                anchors.centerIn: parent
                width: parent.width - 28
                spacing: 6
                RowLayout {
                    Layout.fillWidth: true
                    LabelText {
                        Layout.fillWidth: true
                        text: dialog.preview.label || ""
                        elide: Text.ElideMiddle
                        font.weight: Font.DemiBold
                    }
                    ImButton {
                        text: qsTr("View commit")
                        onClicked: Qt.openUrlExternally(dialog.preview.url)
                    }
                }
                TextInput {
                    objectName: "sourceCommit"
                    text: dialog.preview.commit || ""
                    readOnly: true
                    selectByMouse: true
                    color: Style.ink
                    font.pixelSize: 15
                    font.family: Qt.platform.os === "windows" ? "Consolas" : "monospace"
                    Accessible.name: qsTr("Exact Git commit")
                }
            }
        }
        CheckBox {
            id: trust
            objectName: "sourceTrust"
            visible: !!dialog.preview.commit
            Layout.fillWidth: true
            text: qsTr("I trust this commit to run code with my account’s permissions.")
            font.pixelSize: 14
            palette.highlight: Style.raspberryRed
        }
        LabelText {
            visible: !dialog.preview.commit
            Layout.fillWidth: true
            wrapMode: Text.Wrap
            maximumLineCount: 3
            font.pixelSize: 14
            color: dialog.problem ? Style.raspberryRed : Style.muted
            text: dialog.problem || (dialog.busy ? qsTr("Fetching the revision and checking compatibility…") :
                  qsTr("Review the exact commit before building. This choice applies to one build only."))
        }
        ProgressBar { visible: dialog.busy; indeterminate: dialog.busy; Layout.fillWidth: true }
        RowLayout {
            Layout.topMargin: 5
            spacing: 10
            ImButton {
                objectName: "defaultSource"
                text: qsTr("Local checkout")
                enabled: !dialog.busy
                onClicked: dialog.selected({})
            }
            Item { Layout.fillWidth: true }
            ImButton { text: qsTr("Cancel"); enabled: !dialog.busy; onClicked: dialog.close() }
            ImButtonRed {
                objectName: "sourceAction"
                text: dialog.preview.commit ? qsTr("Use this commit") : qsTr("Check source")
                enabled: !dialog.busy && (dialog.preview.commit ? trust.checked : link.text.trim().length > 0)
                onClicked: {
                    if (dialog.preview.commit) {
                        if (trust.checked) dialog.selected(dialog.preview)
                    } else {
                        dialog.busy = true
                        dialog.problem = ""
                        dialog.backend.resolveSource(link.text.trim(), ref.text.trim())
                    }
                }
            }
        }
    }
}
