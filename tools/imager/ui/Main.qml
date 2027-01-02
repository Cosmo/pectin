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
    property string page: "home"
    property bool bootBuild: false
    property int step: Steps.Device
    readonly property bool canCustomise: action === "build-image" && !revision.commit
    readonly property bool customising: step === Steps.Customise
    property bool busy: false
    property string issue: ""
    property var plan: ({})
    property bool update: false
    readonly property string action: bootBuild ? "build-boot" : update ? "build-update" : "build-image"
    property string previousAction: ""
    property var revision: ({})
    title: "Pectin Imager"
    visible: true
    width: 720
    height: 496
    minimumWidth: 680
    minimumHeight: 480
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

    function home() {
        if (busy || maintenance.busy) return
        page = "home"
        step = Steps.Device
        bootBuild = false
        update = false
        devicePage.chosen = false
        osPage.chosen = false
        resetPlan()
    }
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
        customPage.clearPrivate()
        backend.discardReview()
        if (step >= Steps.Output && step <= Steps.Confirm) {
            options.prepare(true)
            previousAction = action
            step = Steps.Output
        }
    }
    function jump(target) {
        if (busy || target > step || step >= Steps.Building) return
        if (target < 0 || (bootBuild && target < Steps.Output)) {
            if (bootBuild) { home(); page = "drive" }
            else home()
            return
        }
        issue = ""
        plan = ({})
        backend.discardReview()
        step = target === Steps.Customise && !canCustomise ? Steps.Output : target
    }
    function back() {
        if (customising && customPage.remote) {
            issue = ""
            customPage.remote = false
        } else jump(step - 1)
    }
    function reviewOutput() {
        plan = backend.review(action, options.folder, options.outputName, options.archive.trim(),
                              options.image ? options.managerZip : "")
        if (plan.error) {
            issue = plan.error
            step = Steps.Output
            return false
        }
        return true
    }
    function toReview(skip) {
        if (skip) customPage.clearPrivate()
        issue = ""
        if (!reviewOutput()) return
        if (!skip) {
            issue = customPage.personalise()
            if (issue) return
            plan = Object.assign({}, plan, {username: customPage.loginName, ssh: customPage.remoteLogin})
        }
        step = Steps.Confirm
    }
    function advance() {
        if (busy) return
        issue = ""
        if (step === Steps.Device && devicePage.chosen) {
            backend.loadArtwork()
            step = Steps.System
        } else if (step === Steps.System && osPage.chosen) {
            options.prepare(previousAction !== action)
            previousAction = action
            step = Steps.Output
        } else if (step === Steps.Output) {
            if (canCustomise) {
                if (!reviewOutput()) return
                customPage.remote = false
                step = Steps.Customise
            } else toReview(true)
        } else if (customising && customPage.ready) {
            if (!customPage.remote) customPage.remote = true
            else toReview(false)
        } else if (step === Steps.Confirm) begin("")
        else if (step >= Steps.Building) {
            if (!progress.success && !progress.action) step = Steps.Output
            else {
                const built = bootBuild && progress.success && !progress.action
                changeSource({})
                home()
                if (built) {
                    page = "drive"
                    maintenance.setPackage(progress.result)
                }
            }
        }
    }
    function begin(tool) {
        if (busy) return
        page = "build"
        progress.reset(tool)
        issue = backend.run(tool)
        if (!issue) {
            customPage.clearPrivate()
            busy = true
            step = Steps.Building
        }
    }
    function flash(existing) {
        if (backend.openFlash(existing)) {
            flashDialog.hasManager = !existing && !!plan.manager
            flashDialog.open()
        }
    }
    onClosing: close => {
        if (flasher.view.busy || sourceDialog.busy || busy || maintenance.busy) close.accepted = false
        else if (!window.backend.editor.finish(false)) close.accepted = false
        else flasher.dismiss()
    }
    Shortcut {
        sequence: "Escape"
        enabled: window.page === "build" && window.step < Steps.Building && !tools.opened && !flashDialog.opened && !sourceDialog.opened && !settings.opened
        onActivated: window.back()
    }
    Connections {
        target: window.backend
        function onArtworkReady(icons) { osPage.icons = icons }
        function onCompleted(ok, value) {
            window.busy = false
            window.issue = ""
            progress.success = ok
            progress.result = value
            window.step = ok ? Steps.Done : Steps.Building
        }
    }

    Welcome {
        anchors.fill: parent
        visible: window.page === "home"
        onCreate: { window.home(); window.page = "build" }
        onUpdateDrive: { window.page = "drive"; maintenance.start() }
        onFlash: window.flash(true)
        onSettings: settings.open()
    }
    BootPage {
        id: maintenance
        anchors.fill: parent
        anchors.margins: 26
        visible: window.page === "drive"
        backend: window.backend
        onBack: window.home()
        onBuild: {
            window.bootBuild = true
            window.page = "build"
            window.step = Steps.Output
            window.resetPlan()
        }
        onSettings: settings.open()
    }
    ColumnLayout {
        visible: window.page === "build"
        anchors.fill: parent
        anchors.margins: 20
        anchors.bottomMargin: 16
        spacing: 14
        RowLayout {
            Layout.fillHeight: true
            Layout.fillWidth: true
            spacing: 23
            Steps {
                step: window.step
                bootBuild: window.bootBuild
                canCustomise: window.canCustomise
                tool: !!progress.action
                custom: customPage
                onRequested: (target, remote) => {
                    window.jump(target)
                    if (target === Steps.Customise) customPage.remote = remote
                }
            }
            Rectangle { implicitWidth: 1; Layout.fillHeight: true; Layout.topMargin: 32; color: "#aeaeae" }
            ColumnLayout {
                Layout.fillWidth: true
                Layout.fillHeight: true
                Layout.minimumWidth: 0
                Layout.leftMargin: 5
                spacing: 8
                StackLayout {
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                    Layout.fillHeight: true
                    currentIndex: Math.min(window.step, Steps.Building)
                    Catalog { id: devicePage; devices: true; onNext: window.advance() }
                    Catalog { id: osPage; devices: false; onNext: window.advance() }
                    Options { id: options; backend: window.backend; action: window.action }
                    Customisation {
                        id: customPage
                        backend: window.backend
                        onProceed: window.advance()
                        onEdited: if (window.customising) window.issue = ""
                    }
                    Review { plan: window.plan; info: window.info }
                    Progress { id: progress; backend: window.backend; busy: window.busy; image: window.action === "build-image"; boot: window.bootBuild }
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
                Layout.preferredWidth: 160
                text: qsTr("APP OPTIONS")
                enabled: !window.busy && window.step < Steps.Building
                onClicked: settings.open()
            }
            ImButton {
                objectName: "skipCustomisation"
                Layout.leftMargin: 42
                visible: window.customising
                text: qsTr("SKIP CUSTOMISATION")
                onClicked: window.toReview(true)
            }
            Item { Layout.fillWidth: true }
            ImButton {
                objectName: "back"
                visible: window.step <= Steps.Confirm
                text: qsTr("BACK")
                onClicked: window.back()
            }
            ImButton {
                objectName: visible ? "next" : "otherNext"
                visible: window.step === Steps.Done && progress.image && !progress.action
                text: qsTr("NEW BUILD")
                onClicked: window.advance()
            }
            ImButtonRed {
                objectName: visible ? "next" : "hiddenNext"
                visible: !(window.step === Steps.Done && progress.image && !progress.action)
                enabled: !window.busy && (window.step === Steps.Device ? devicePage.chosen :
                         window.step === Steps.System ? osPage.chosen : window.step === Steps.Output ? options.ready :
                         window.customising ? customPage.ready : true)
                text: window.step < Steps.Confirm ? qsTr("NEXT") : window.step === Steps.Confirm ? qsTr("BUILD") :
                      window.busy ? qsTr("BUILDING") : window.step === Steps.Done || progress.action ? qsTr("DONE") : qsTr("BACK")
                onClicked: window.advance()
            }
            ImButtonRed {
                objectName: "flashBuilt"
                visible: window.step === Steps.Done && progress.success && !progress.action && progress.image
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
                visible: window.page === "build" && !window.bootBuild
                LabelText { text: qsTr("Build"); font.weight: Font.DemiBold; Layout.fillWidth: true }
                ImComboBox {
                    id: choices
                    objectName: "choices"
                    model: [qsTr("Disk image"), qsTr("Legacy Pi update")]
                    Layout.preferredWidth: 182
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
                        const update = choices.currentIndex === 1
                        if (window.page === "build" && !window.bootBuild && window.update !== update) {
                            window.update = update
                            window.resetPlan()
                        }
                        settings.close()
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
