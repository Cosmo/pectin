pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "controls"

Dialog {
    id: dialog
    objectName: "flashDialog"
    required property var controller
    readonly property var stateInfo: controller ? controller.view : ({stage: "idle", busy: false, items: [], selected: 0})
    readonly property string stage: stateInfo.stage
    readonly property bool confirm: stage === "confirm"
    readonly property bool choosing: stage === "choose"
    readonly property bool checking: stage === "checking"
    readonly property bool writing: stage === "writing"
    readonly property bool failed: stage === "failed"
    readonly property bool completed: stage === "done"
    readonly property bool busy: stateInfo.busy
    anchors.centerIn: parent
    width: Math.min(parent.width - 44, 670)
    padding: 19
    modal: true
    focus: true
    closePolicy: busy ? Popup.NoAutoClose : Popup.CloseOnEscape
    background: Rectangle { radius: 15; color: "white" }
    onClosed: {
        consent.clear()
        mode.currentIndex = 0
        controller.dismiss()
    }
    onStageChanged: {
        consent.clear()
        if (stage === "confirm") Qt.callLater(() => { if (dialog.confirm) consent.forceActiveFocus() })
    }
    contentItem: ColumnLayout {
        spacing: 10
        LabelText {
            visible: !!text
            Layout.fillWidth: true
            text: dialog.stateInfo.cleanup || ""
            color: Style.raspberryRed
            wrapMode: Text.Wrap
        }
        RowLayout {
            spacing: 14
            Rectangle {
                implicitHeight: 48
                implicitWidth: 48
                radius: 12
                color: dialog.completed ? Style.green : Style.tint
                Image {
                    anchors.centerIn: parent
                    source: dialog.completed ? "assets/check.svg" : "assets/card.svg"
                    sourceSize: Qt.size(28, 28)
                }
            }
            ColumnLayout {
                spacing: 2
                Layout.fillWidth: true
                LabelText {
                    font.pixelSize: 23
                    font.weight: Font.Bold
                    text: dialog.confirm ? qsTr("Erase this drive?") :
                          dialog.writing ? qsTr("Writing and verifying") :
                          dialog.completed ? qsTr("Drive verified") :
                          dialog.failed ? qsTr("Flash stopped") :
                          dialog.checking ? qsTr("Checking the image") : qsTr("Flash and verify")
                }
            }
        }
        Rectangle { Layout.fillWidth: true; implicitHeight: 1; color: Style.line }
        ColumnLayout {
            spacing: 4
            Layout.fillWidth: true
            LabelText { text: qsTr("Disk image"); color: Style.muted; font.pixelSize: 13 }
            LabelText {
                Layout.fillWidth: true
                text: dialog.stateInfo.file || ""
                wrapMode: Text.WrapAnywhere
                maximumLineCount: 2
                font.weight: Font.DemiBold
            }
            LabelText {
                Layout.fillWidth: true
                elide: Text.ElideMiddle
                text: dialog.stateInfo.folder || ""
                color: Style.muted
                font.pixelSize: 13
            }
        }
        ColumnLayout {
            visible: dialog.choosing || dialog.stage === "scanning"
            Layout.fillWidth: true
            spacing: 8
            LabelText { text: qsTr("Destination drive"); font.weight: Font.DemiBold }
            RowLayout {
                spacing: 10
                ImComboBox {
                    id: drive
                    objectName: "flashDrive"
                    Layout.fillWidth: true
                    Layout.minimumWidth: 1
                    Layout.preferredWidth: 1
                    Layout.preferredHeight: 44
                    Accessible.name: qsTr("Select a drive to erase")
                    model: [qsTr("Choose an external drive")].concat(dialog.stateInfo.items)
                    currentIndex: dialog.stateInfo.selected
                    enabled: dialog.choosing && count > 1
                    displayText: dialog.choosing ? currentText : qsTr("Looking for drives…")
                }
                ImButton { text: qsTr("Refresh"); enabled: dialog.choosing; onClicked: dialog.controller.refresh() }
            }
            RowLayout {
                visible: !!dialog.stateInfo.windows
                spacing: 12
                LabelText { text: qsTr("Flash mode"); font.weight: Font.DemiBold }
                ImComboBox {
                    id: mode
                    objectName: "flashMode"
                    Layout.fillWidth: true
                    Layout.preferredHeight: 38
                    Accessible.name: qsTr("Flash mode")
                    model: [qsTr("Standard - Raspberry Pi Imager"), qsTr("Sparse Flash - experimental")]
                    enabled: dialog.choosing
                }
            }
            LabelText {
                visible: !!dialog.stateInfo.windows && mode.currentIndex === 1
                Layout.fillWidth: true
                wrapMode: Text.Wrap
                font.pixelSize: 13
                text: qsTr("Write and verify used blocks. Skipped space may retain old data.")
            }
            LabelText {
                visible: !!text
                Layout.fillWidth: true
                color: Style.muted
                font.pixelSize: 14
                wrapMode: Text.Wrap
                text: dialog.stateInfo.message || ""
            }
            LabelText {
                visible: dialog.stateInfo.linux || false
                Layout.fillWidth: true
                color: Style.muted
                font.pixelSize: 13
                wrapMode: Text.Wrap
                text: qsTr("On Linux the first check downloads the verified Imager CLI into your workspace.")
            }
        }
        Rectangle {
            visible: !dialog.choosing && dialog.stage !== "scanning" && !!dialog.stateInfo.target
            Layout.fillWidth: true
            implicitHeight: details.implicitHeight + 28
            color: dialog.confirm ? Style.tint : "#f5f7f9"
            border.color: dialog.confirm ? "#f2cad4" : "#e3e8ed"
            radius: 9
            ColumnLayout {
                id: details
                anchors.centerIn: parent
                width: parent.width - 28
                spacing: 6
                LabelText {
                    Layout.fillWidth: true
                    wrapMode: Text.Wrap
                    text: !dialog.confirm ? qsTr("Destination drive") : dialog.stateInfo.sparse ?
                          qsTr("This replaces all partitions. Skipped space may retain old data.") :
                          qsTr("All data on this drive will be permanently erased.")
                    color: dialog.confirm ? Style.raspberryRed : Style.muted
                    font.weight: Font.DemiBold
                    font.pixelSize: 14
                }
                LabelText {
                    objectName: "flashTarget"
                    text: dialog.stateInfo.target || ""
                    font.pixelSize: 16
                    font.weight: Font.Bold
                    Layout.fillWidth: true
                    wrapMode: Text.Wrap
                    maximumLineCount: 3
                }
                LabelText {
                    objectName: "freeSpaceNotice"
                    visible: dialog.confirm && !!dialog.stateInfo.unallocated
                    text: (dialog.stateInfo.sparse ? qsTr("%1 GB will remain unallocated.") :
                           qsTr("%1 GB will remain unallocated. The entire drive will be written."))
                          .arg((Number(dialog.stateInfo.unallocated || 0) / 1e9).toFixed(2))
                    Layout.fillWidth: true
                    wrapMode: Text.Wrap
                    font.pixelSize: 13
                }
                LabelText {
                    visible: dialog.confirm
                    objectName: "flashScope"
                    Layout.fillWidth: true
                    wrapMode: Text.Wrap
                    text: (dialog.stateInfo.device || "") + (dialog.stateInfo.sparse ?
                          qsTr("   Sparse Flash   %1 GB per pass").arg((Number(dialog.stateInfo.transfer || 0) / 1e9).toFixed(2)) : "")
                    color: Style.muted
                    font.pixelSize: 13
                }
            }
        }
        ColumnLayout {
            visible: dialog.confirm
            Layout.fillWidth: true
            spacing: 9
            LabelText {
                Layout.fillWidth: true
                font.pixelSize: 13
                color: Style.muted
                wrapMode: Text.WrapAnywhere
                text: (dialog.stateInfo.sparse ? qsTr("Image SHA-256   ") : qsTr("Write SHA-256   ")) + (dialog.stateInfo.digest || "")
            }
            LabelText {
                Layout.fillWidth: true
                wrapMode: Text.Wrap
                text: qsTr("Type ERASE to confirm.")
            }
            ImTextField {
                id: consent
                objectName: "eraseConfirmation"
                Layout.fillWidth: true
                placeholderText: "ERASE"
                maximumLength: 12
                Accessible.name: qsTr("Type ERASE to confirm")
            }
        }
        ColumnLayout {
            Layout.fillWidth: true
            visible: dialog.writing || dialog.checking
            spacing: 9
            RowLayout {
                LabelText {
                    Layout.fillWidth: true
                    font.weight: Font.DemiBold
                    text: dialog.stateInfo.phase || qsTr("Rechecking the destination")
                }
                LabelText {
                    visible: dialog.stateInfo.percent >= 0
                    text: dialog.stateInfo.percent + "%"
                }
            }
            LabelText {
                objectName: "transferStats"
                text: dialog.stateInfo.detail || ""
                visible: !!text
                color: Style.muted
                Layout.fillWidth: true
                font.pixelSize: 14
            }
            ProgressBar {
                Layout.fillWidth: true
                from: 0
                to: 100
                value: Math.max(0, dialog.stateInfo.percent || 0)
                indeterminate: dialog.busy && dialog.stateInfo.percent < 0
                palette.highlight: Style.raspberryRed
            }
            LabelText {
                color: Style.muted
                font.pixelSize: 14
                Layout.fillWidth: true
                wrapMode: Text.Wrap
                text: dialog.writing ? qsTr("Keep the drive connected.")
                                     : qsTr("Checking before writing…")
            }
        }
        LabelText {
            visible: dialog.failed || dialog.completed
            Layout.fillWidth: true
            wrapMode: Text.Wrap
            maximumLineCount: 7
            color: dialog.failed ? Style.raspberryRed : Style.green
            text: dialog.failed ? dialog.stateInfo.message :
                  dialog.stateInfo.sparse ? qsTr("All written ranges verified. Safely eject the drive before connecting it to your Raspberry Pi 5.") :
                  qsTr("Raspberry Pi Imager finished writing and verifying. After ejection, connect the drive to your Raspberry Pi 5.")
            Accessible.role: Accessible.AlertMessage
        }
        RowLayout {
            Layout.topMargin: 4
            spacing: 9
            ImButton {
                visible: !!dialog.stateInfo.log
                text: qsTr("Open log")
                onClicked: dialog.controller.showLog()
            }
            ImButton {
                visible: dialog.failed && !!dialog.stateInfo.install
                text: qsTr("Get Imager")
                onClicked: Qt.openUrlExternally("https://github.com/raspberrypi/rpi-imager/releases/tag/v" + dialog.stateInfo.version)
            }
            Item { Layout.fillWidth: true }
            ImButton {
                objectName: "flashCancel"
                visible: !dialog.completed && !dialog.writing
                enabled: !dialog.busy || dialog.checking
                text: dialog.failed ? qsTr("Close") : qsTr("Cancel")
                onClicked: dialog.checking ? dialog.controller.cancel() : dialog.close()
            }
            ImButtonRed {
                objectName: "flashAction"
                visible: !dialog.busy
                enabled: dialog.choosing ? drive.currentIndex > 0 :
                         dialog.confirm ? consent.text === "ERASE" : dialog.failed || dialog.completed
                text: dialog.choosing ? qsTr("Check image") :
                      dialog.confirm ? qsTr("Erase and flash") :
                      dialog.failed ? qsTr("Select again") : qsTr("Done")
                onClicked: {
                    if (dialog.choosing) dialog.controller.check(drive.currentIndex, mode.currentIndex === 1)
                    else if (dialog.confirm) dialog.controller.confirm(consent.text)
                    else if (dialog.failed) dialog.controller.refresh()
                    else if (dialog.completed) dialog.close()
                }
            }
        }
    }
}
