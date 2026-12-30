pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "controls"

ApplicationWindow {
    id: window
    required property var backend
    required property var flasher
    readonly property var info: backend.info()
    property int step: 0
    property bool busy: false
    property string issue: ""
    property var plan: ({})
    property bool update: false
    readonly property string action: update ? "build-update" : "build-image"
    property string previousAction: ""
    property var revision: ({})
    title: "Pectin Imager"
    visible: true
    width: 800
    height: 570
    minimumWidth: 720
    minimumHeight: 536
    color: "white"
    palette.window: "white"
    palette.base: "white"
    palette.button: "white"
    palette.light: "#f5f6f7"
    palette.mid: "#a8afbc"
    palette.dark: "#727884"
    palette.text: Style.ink
    palette.buttonText: Style.ink
    palette.windowText: Style.ink
    palette.highlight: Style.raspberryRed
    palette.highlightedText: "white"

    function changeSource(value) {
        if (!backend.selectSource(value.commit || "")) return false
        revision = value
        resetPlan()
        return true
    }
    function resetPlan() {
        issue = ""
        previousAction = ""
        plan = ({})
        if (step === 2 || step === 3) {
            options.prepare(true)
            previousAction = action
            step = 2
        }
    }
    function jump(target) {
        if (busy || target > step || step >= 4) return
        issue = ""
        step = target
    }
    function advance() {
        if (busy) return
        issue = ""
        if (step === 0 && devicePage.chosen) {
            backend.loadArtwork()
            step = 1
        }
        else if (step === 1 && osPage.chosen) {
            options.prepare(previousAction !== action)
            previousAction = action
            step = 2
        } else if (step === 2) {
            plan = backend.review(action, options.output.trim(), options.capacity, options.archive.trim(), options.driveIndex)
            if (plan.error) issue = plan.error
            else step = 3
        } else if (step === 3) begin("")
        else if (step >= 4) {
            if (!progress.success && !progress.action) step = 2
            else {
                changeSource({})
                devicePage.chosen = false
                osPage.chosen = false
                step = 0
            }
        }
    }
    function begin(tool) {
        if (busy) return
        progress.reset(tool)
        issue = backend.run(tool)
        if (!issue) {
            busy = true
            step = 4
        }
    }
    function flash(existing) {
        if (backend.openFlash(existing)) flashDialog.open()
    }
    onClosing: close => {
        if (flasher.view.busy || sourceDialog.busy || busy) close.accepted = false
        else flasher.dismiss()
    }
    Shortcut {
        sequence: "Escape"
        enabled: window.step > 0 && window.step < 4 && !tools.opened && !flashDialog.opened && !sourceDialog.opened && !settings.opened
        onActivated: window.jump(window.step - 1)
    }
    Connections {
        target: window.backend
        function onArtworkReady(icons) { osPage.icons = icons }
        function onCompleted(ok, value) {
            window.busy = false
            window.issue = ""
            progress.success = ok
            progress.result = value
            window.step = ok ? 5 : 4
        }
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 22
        spacing: 16
        RowLayout {
            Layout.fillHeight: true
            Layout.fillWidth: true
            spacing: 23
            ColumnLayout {
                Layout.preferredWidth: 164
                Layout.maximumWidth: 164
                Layout.fillHeight: true
                spacing: 5
                LabelText {
                    text: qsTr("Setup steps")
                    color: Style.raspberryRed
                    font.weight: Font.Bold
                    font.pixelSize: 16
                    Layout.bottomMargin: 10
                }
                Repeater {
                    model: [qsTr("Device"), qsTr("OS"), window.update ? qsTr("Output") : qsTr("Storage"),
                            qsTr("Review"), qsTr("Build"), qsTr("Done")]
                    delegate: AbstractButton {
                        id: nav
                        required property int index
                        required property string modelData
                        readonly property bool active: index === window.step
                        readonly property bool past: index < window.step && (!progress.action || window.step < 4)
                        Layout.fillWidth: true
                        Layout.preferredHeight: 40
                        enabled: past && window.step < 4
                        Accessible.name: modelData
                        Accessible.selected: active
                        leftPadding: 10
                        background: Rectangle {
                            radius: 4
                            color: nav.active ? Style.raspberryRed : nav.enabled && (nav.hovered || nav.activeFocus) ? Style.tint : "transparent"
                        }
                        contentItem: LabelText {
                            text: nav.modelData
                            color: nav.active ? "white" : nav.past ? Style.raspberryRed : "#707785"
                            font.pixelSize: 15
                        }
                        onClicked: window.jump(index)
                    }
                }
                Item { Layout.fillHeight: true }
            }
            Rectangle { implicitWidth: 1; Layout.fillHeight: true; Layout.topMargin: 32; color: "#b3b6bc" }
            ColumnLayout {
                Layout.fillWidth: true
                Layout.fillHeight: true
                Layout.minimumWidth: 0
                spacing: 8
                StackLayout {
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                    Layout.fillHeight: true
                    currentIndex: Math.min(window.step, 4)
                    Catalog { id: devicePage; devices: true; onNext: window.advance() }
                    Catalog { id: osPage; devices: false; onNext: window.advance() }
                    Options { id: options; backend: window.backend; action: window.action }
                    Review { plan: window.plan; info: window.info }
                    Progress { id: progress; backend: window.backend; busy: window.busy; image: !window.update }
                }
                LabelText {
                    objectName: "issue"
                    visible: !!text
                    Layout.fillWidth: true
                    text: window.issue
                    color: Style.raspberryRed
                    font.pixelSize: 13
                    maximumLineCount: 3
                    wrapMode: Text.Wrap
                    Accessible.role: Accessible.AlertMessage
                }
            }
        }
        RowLayout {
            spacing: 10
            ImButton {
                objectName: "settingsButton"
                Layout.preferredWidth: 164
                text: qsTr("APP OPTIONS")
                enabled: !window.busy && window.step < 4
                onClicked: settings.open()
            }
            Item { Layout.fillWidth: true }
            ImButton {
                objectName: "back"
                visible: window.step >= 1 && window.step <= 3
                text: qsTr("BACK")
                onClicked: window.jump(window.step - 1)
            }
            ImButton {
                objectName: visible ? "next" : "otherNext"
                visible: window.step === 5 && progress.image && !progress.action
                text: qsTr("NEW BUILD")
                onClicked: window.advance()
            }
            ImButtonRed {
                objectName: visible ? "next" : "hiddenNext"
                visible: !(window.step === 5 && progress.image && !progress.action)
                enabled: !window.busy && (window.step === 0 ? devicePage.chosen :
                         window.step === 1 ? osPage.chosen : window.step === 2 ? options.ready : true)
                text: [qsTr("NEXT"), qsTr("NEXT"), qsTr("NEXT"), qsTr("BUILD"),
                       window.busy ? qsTr("BUILDING") : progress.action ? qsTr("DONE") : qsTr("BACK"),
                       qsTr("DONE")][window.step]
                onClicked: window.advance()
            }
            ImButtonRed {
                objectName: "flashBuilt"
                visible: window.step === 5 && progress.success && !progress.action && progress.image
                text: qsTr("FLASH AND VERIFY")
                onClicked: window.flash(false)
            }
        }
    }
    Dialog {
        id: settings
        objectName: "appOptions"
        anchors.centerIn: parent
        modal: true
        padding: 30
        width: 458
        background: Rectangle { color: "#f6f6f6"; radius: 10 }
        onOpened: choices.currentIndex = window.update ? 1 : 0
        contentItem: ColumnLayout {
            spacing: 18
            LabelText { Layout.alignment: Qt.AlignHCenter; text: qsTr("App Options"); font.pixelSize: 17; font.weight: Font.Bold; Layout.bottomMargin: 12 }
            RowLayout {
                LabelText { text: qsTr("Build"); font.weight: Font.DemiBold; Layout.fillWidth: true }
                ImComboBox {
                    id: choices
                    objectName: "choices"
                    model: [qsTr("Disk image"), qsTr("Pi update")]
                    Layout.preferredWidth: 152
                    Layout.preferredHeight: 34
                    font.pixelSize: 14
                    Accessible.name: qsTr("Build type")
                }
            }
            RowLayout {
                LabelText { text: qsTr("Tools and storage"); font.weight: Font.DemiBold; Layout.fillWidth: true }
                ImButton { objectName: "editTools"; text: qsTr("EDIT"); onClicked: { settings.close(); tools.open() } }
            }
            RowLayout {
                LabelText { text: qsTr("Source"); font.weight: Font.DemiBold; Layout.fillWidth: true }
                LabelText {
                    objectName: "sourceChoice"
                    text: window.revision.commit ? window.revision.commit.slice(0, 7) : qsTr("Local checkout")
                    color: Style.muted
                    Layout.rightMargin: 8
                    HoverHandler { id: sourceHover }
                    ToolTip.visible: sourceHover.hovered
                    ToolTip.text: window.revision.commit || window.info.repository
                }
                ImButton { objectName: "changeSource"; text: qsTr("EDIT"); onClicked: { settings.close(); sourceDialog.open() } }
            }
            RowLayout {
                LabelText { text: qsTr("Flash existing image"); font.weight: Font.DemiBold; Layout.fillWidth: true }
                ImButton { objectName: "flashExisting"; text: qsTr("OPEN"); onClicked: { settings.close(); window.flash(true) } }
            }
            RowLayout {
                Layout.topMargin: 16
                Item { Layout.fillWidth: true }
                ImButton { text: qsTr("CANCEL"); onClicked: settings.close() }
                ImButtonRed {
                    objectName: "saveOptions"
                    text: qsTr("SAVE")
                    onClicked: {
                        window.update = choices.currentIndex === 1
                        settings.close()
                        window.resetPlan()
                    }
                }
            }
        }
    }
    SourceDialog {
        id: sourceDialog
        backend: window.backend
        info: window.info
        current: window.revision
        onSelected: value => { if (window.changeSource(value)) close() }
    }
    FlashDialog { id: flashDialog; controller: window.flasher }
    Tools {
        id: tools
        backend: window.backend
        brew: window.info.brew
        onSaved: window.resetPlan()
        onRequested: action => window.begin(action)
    }
}
