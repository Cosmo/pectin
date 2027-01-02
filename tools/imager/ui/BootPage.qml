pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "controls"

ColumnLayout {
    id: page
    required property var backend
    signal back()
    signal build()
    signal settings()
    property bool busy: false
    property string request: ""
    property string packageFile: ""
    property string backupFile: ""
    property var result: ({})
    property var report: ({})
    property bool done: false
    readonly property var disk: drives.currentIndex >= 0 ? drives.model[drives.currentIndex] : null
    readonly property bool restore: tasks.currentIndex === 1
    readonly property string mode: restore ? "restore" : "package"
    readonly property string file: restore ? backupFile : packageFile
    readonly property bool reviewed: !!result.token && !done
    readonly property bool paired: !!result.paired
    readonly property bool staged: paired && done
    readonly property var buffer: backend && backend.editor ? backend.editor.view : ({})
    readonly property bool editing: !!buffer.name
    readonly property bool locked: busy || reviewed || done || editing
    readonly property bool mounted: !!report.point
    readonly property bool canMount: report.point !== undefined
    readonly property bool needsMount: Qt.platform.os === "linux" && !mounted
    spacing: 10

    function start() {
        packageFile = ""
        backupFile = ""
        tasks.currentIndex = 0
        refresh()
    }
    function refresh() {
        result = ({})
        report = ({})
        done = false
        drives.model = []
        run("list")
    }
    function inspect() {
        result = ({})
        report = ({})
        if (visible && disk) run("inspect")
    }
    function setPackage(path) {
        result = ({})
        tasks.currentIndex = 0
        packageFile = path
    }
    function run(op) {
        if (busy || editing || (!disk && op !== "list")) return
        const value = op === mode ? file : ""
        busy = backend.bootRequest(op, disk ? disk.key : "", disk ? disk.identity : "", value, result.token || "")
        if (busy) request = op
    }
    function edit(name) {
        if (locked || !disk || !report.snapshot) return
        const error = backend.bootEdit(disk.key, disk.identity, name, report[name.split(".")[0]], report.snapshot)
        result = error ? {error: error} : ({})
    }
    Connections {
        target: page.backend ? page.backend.editor : null
        function onSynced(reply) {
            const name = page.buffer.name
            const files = page.report.files.map(row => row.name === name
                ? { name: name, size: reply.bytes } : row)
            page.report = Object.assign({}, page.report, reply, {files: files})
            page.result = reply
        }
    }
    Connections {
        target: page.backend
        function onBootResult(reply) {
            page.busy = false
            const writing = page.reviewed
            if (reply.items) {
                drives.model = reply.items
                drives.currentIndex = reply.items.length === 1 ? 0 : -1
                if (!page.packageFile) page.packageFile = reply.latest
                // Wait for the combo box to publish its selected model row.
                if (reply.items.length === 1) Qt.callLater(page.inspect)
                return
            }
            if (page.request === "inspect" || page.request === "mount" || page.request === "unmount") {
                if (reply.point !== undefined) {
                    if (page.request === "inspect" || Qt.platform.os === "linux") page.report = reply
                    else page.report = Object.assign({}, page.report, {point: reply.point})
                }
                page.result = reply.error || reply.backup ? reply : ({})
                return
            }
            page.result = reply
            page.done = (writing || !!reply.alreadyStaged) && !reply.error
        }
    }
    RowLayout {
        LabelText {
            Layout.fillWidth: true
            font.pixelSize: 23
            font.weight: Font.Bold
            text: page.staged ? qsTr("Finish on your Pi") : page.done ? qsTr("Done") : page.reviewed ? qsTr("Review changes") : qsTr("Update a drive")
        }
        ImButton {
            visible: !page.done && !page.reviewed
            text: qsTr("APP OPTIONS")
            enabled: !page.locked
            onClicked: page.settings()
        }
    }
    RowLayout {
        Layout.topMargin: 5
        visible: !page.staged
        enabled: !page.locked
        ImComboBox {
            id: drives
            objectName: "bootDrive"
            Layout.fillWidth: true
            Layout.minimumWidth: 0
            Layout.preferredHeight: 38
            textRole: "label"
            model: []
            displayText: currentIndex >= 0 ? currentText : count ? qsTr("Choose a drive") :
                         page.busy ? qsTr("Finding drives...") : qsTr("No external drive")
            Accessible.name: qsTr("Drive")
            onActivated: page.inspect()
        }
        ImButton {
            objectName: "bootRefresh"
            text: qsTr("REFRESH")
            visible: !page.reviewed && !page.done
            onClicked: page.refresh()
        }
    }
    RowLayout {
        Layout.fillWidth: true
        visible: !page.reviewed && !page.done
        LabelText {
            objectName: "bootPoint"
            Layout.fillWidth: true
            Layout.minimumWidth: 0
            font.weight: Font.DemiBold
            text: !page.disk ? "" : page.mounted ? "BOOT   " + page.report.point :
                  page.needsMount && page.canMount ? qsTr("BOOT is not mounted") : "BOOT"
            elide: Text.ElideMiddle
        }
        ImButton {
            objectName: "bootFiles"
            text: qsTr("VIEW FILES")
            visible: !!page.report.files
            enabled: !page.locked
            onClicked: contents.open()
        }
        ImButton {
            objectName: "bootMount"
            text: page.mounted ? qsTr("UNMOUNT") : qsTr("MOUNT")
            visible: page.canMount
            enabled: !page.locked
            onClicked: page.run(page.mounted ? "unmount" : "mount")
        }
    }
    ColumnLayout {
        visible: !page.reviewed && !page.done
        Layout.fillWidth: true
        spacing: 0
        Repeater {
            model: ["config.txt", "cmdline.txt"]
            delegate: RowLayout {
                id: entry
                required property string modelData
                Layout.fillWidth: true
                Layout.preferredHeight: 40
                LabelText {
                    text: entry.modelData
                    Layout.fillWidth: true
                    Layout.leftMargin: 12
                    color: page.buffer.name === text ? Style.raspberryRed : Style.ink
                }
                ImButton {
                    objectName: entry.modelData === "config.txt" ? "editConfig" : "editCmdline"
                    text: qsTr("EDIT")
                    accessibleDescription: entry.modelData
                    enabled: !!page.report.snapshot && !page.locked
                    onClicked: page.edit(entry.modelData)
                }
            }
        }
        Rectangle { color: Style.line; Layout.fillWidth: true; implicitHeight: 1; Layout.topMargin: 8 }
    }
    RowLayout {
        visible: !page.editing && !page.staged
        enabled: !page.locked
        LabelText { Layout.fillWidth: true; text: qsTr("Action"); font.weight: Font.DemiBold }
        ImComboBox {
            id: tasks
            objectName: "bootTask"
            Layout.preferredWidth: 218
            Layout.preferredHeight: 34
            model: [qsTr("Update Pectin"), qsTr("Restore backup")]
            Accessible.name: qsTr("Action")
            onActivated: page.result = ({})
        }
    }
    RowLayout {
        visible: !page.editing && !page.staged
        LabelText {
            Layout.fillWidth: true
            Layout.minimumWidth: 0
            text: page.file ? page.file.replace(/^.*[\\/]/, "") :
                  page.restore ? qsTr("Choose a backup") : qsTr("Choose a BOOT package")
            HoverHandler { id: fileHover }
            ToolTip.visible: fileHover.hovered && !!page.file
            ToolTip.text: page.file
            font.pixelSize: 14
            elide: Text.ElideMiddle
            color: Style.muted
        }
        ImButton {
            text: qsTr("BROWSE")
            visible: !page.reviewed && !page.done
            enabled: !page.busy
            onClicked: {
                const path = page.backend.browse(page.mode, "")
                if (path) {
                    page.result = ({})
                    if (page.restore) page.backupFile = path
                    else page.packageFile = path
                }
            }
        }
        ImButton {
            objectName: "buildBoot"
            visible: !page.restore && !page.reviewed && !page.done
            enabled: !page.busy
            text: qsTr("BUILD NEW")
            onClicked: page.build()
        }
    }
    LabelText {
        visible: page.editing
        Layout.fillWidth: true
        wrapMode: Text.Wrap
        font.weight: Font.DemiBold
        text: visible ? qsTr("Save %1 in your editor to update BOOT.").arg(page.buffer.name) : ""
    }
    LabelText {
        visible: page.staged
        Layout.fillWidth: true
        wrapMode: Text.Wrap
        text: qsTr("On the Pi, open Pectin Manager → Software Update. Check the package and compare this code.")
    }
    LabelText {
        visible: page.staged
        Layout.fillWidth: true
        objectName: "pairCode"
        text: page.result.script ? page.result.script.slice(0, 24).toUpperCase().match(/.{4}/g).join(" ") : ""
        font.family: "monospace"
        font.weight: Font.DemiBold
        font.pixelSize: 17
    }
    ScrollView {
        visible: page.staged
        Layout.fillWidth: true
        Layout.preferredHeight: 52
        Layout.minimumHeight: 45
        clip: true
        ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
        TextArea {
            id: instructions
            objectName: "pairCommand"
            readOnly: true
            selectByMouse: true
            wrapMode: TextEdit.WrapAnywhere
            font.pixelSize: 13
            color: "#152738"
            text: page.staged ? page.result.launch : ""
            background: Rectangle { color: "#f5f7fa"; radius: 5 }
        }
    }
    LabelText {
        visible: page.staged
        Layout.fillWidth: true
        text: qsTr("Terminal is optional. Use the actual BOOT path and run check first.")
        wrapMode: Text.Wrap
        font.pixelSize: 14
        color: Style.muted
    }
    Item { Layout.fillHeight: true }
    LabelText {
        visible: page.paired && page.reviewed && !page.restore
        Layout.fillWidth: true
        wrapMode: Text.Wrap
        text: page.result.launcherOnly ? qsTr("Keep both versions and add the launcher to BOOT.") :
              page.result.firmwareCount ? qsTr("Back up kernel, Metal and %1 firmware files. Finish on the Pi.").arg(page.result.firmwareCount) :
              qsTr("Save a backup here and copy both versions to BOOT. Install on the Pi.")
    }
    LabelText {
        readonly property var details: page.result.version ? page.result : page.report
        visible: !!details.version && !page.staged
        Layout.fillWidth: true
        text: visible ? "macOS " + details.version + "   \u00b7   26B131     Kernel " + details.kernel.slice(0, 12)
                        + (details.target ? " \u2192 " + details.target.slice(0, 12) : "") : ""
        font.pixelSize: 14
        color: Style.muted
    }
    LabelText {
        objectName: "bootStatus"
        visible: !!text
        Layout.fillWidth: true
        wrapMode: Text.WrapAnywhere
        maximumLineCount: 3
        font.pixelSize: 14
        color: page.result.error || page.buffer.error ? Style.raspberryRed :
               page.busy || page.buffer.saving || page.buffer.pending ? Style.muted : Style.green
        text: page.editing ? (page.buffer.saving || page.buffer.pending ? qsTr("Saving to BOOT...") :
                              page.buffer.error || page.buffer.message || "") :
              page.busy ? (page.request === "inspect" ? qsTr("Reading BOOT and macOS...") : qsTr("Working...")) :
              page.result.error || (page.reviewed && !page.restore && !page.paired ? qsTr("A backup will be saved on this computer.") :
                                    page.result.message || "")
    }
    RowLayout {
        enabled: !page.busy
        ImButton {
            objectName: "bootBack"
            text: qsTr("BACK")
            visible: !page.editing
            onClicked: {
                if (page.reviewed) page.result = ({})
                else if (page.done) page.start()
                else page.back()
            }
        }
        ImButton { visible: !!page.result.backup; text: qsTr("SHOW BACKUP"); onClicked: page.backend.reveal("recovery") }
        Item { Layout.fillWidth: true }
        ImButton {
            objectName: "copyPair"
            visible: page.staged
            text: qsTr("COPY COMMAND")
            onClicked: {
                instructions.selectAll()
                instructions.copy()
            }
        }
        ImButton {
            objectName: "retryEdit"
            text: qsTr("RETRY")
            visible: !!page.buffer.error
            onClicked: page.backend.editor.retry()
        }
        ImButtonRed {
            objectName: "endEdit"
            visible: page.editing
            text: page.buffer.error ? qsTr("DISCARD") : qsTr("DONE")
            enabled: !page.buffer.saving && !page.buffer.pending
            onClicked: page.backend.editor.finish(!!page.buffer.error)
        }
        ImButtonRed {
            objectName: "bootNext"
            visible: !page.editing
            enabled: page.done || (!!page.disk && !!page.file && !page.needsMount && (page.restore || !!page.report.snapshot))
            text: page.done ? qsTr("DONE") : !page.reviewed ? qsTr("CHECK") :
                  page.result.repair ? qsTr("REPAIR BOOT") : page.paired ? qsTr("STAGE") :
                  page.restore ? qsTr("RESTORE") : qsTr("APPLY")
            onClicked: {
                if (page.done) page.back()
                else page.run(page.mode)
            }
        }
    }
    Dialog {
        id: contents
        objectName: "bootContents"
        anchors.centerIn: parent
        width: Math.min(page.width, 540)
        height: Math.min(page.height, 406)
        modal: true
        focus: true
        padding: 20
        background: Rectangle { color: "white"; radius: 10 }
        contentItem: ColumnLayout {
            LabelText { font.weight: Font.Bold; font.pixelSize: 19; text: qsTr("BOOT files") }
            ListView {
                objectName: "bootListing"
                Layout.fillWidth: true
                Layout.fillHeight: true
                Layout.topMargin: 10
                clip: true
                boundsBehavior: Flickable.StopAtBounds
                model: page.report.files || []
                ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }
                delegate: RowLayout {
                    required property var modelData
                    width: ListView.view.width - 14
                    height: 32
                    LabelText {
                        Layout.fillWidth: true
                        Layout.minimumWidth: 0
                        font.pixelSize: 14
                        text: modelData.name
                        elide: Text.ElideMiddle
                    }
                    LabelText {
                        font.pixelSize: 13
                        color: Style.muted
                        text: modelData.size < 0 ? qsTr("Folder") : Number(modelData.size).toLocaleString(Qt.locale(), "f", 0) + " B"
                    }
                }
            }
            RowLayout {
                LabelText { visible: !!page.report.truncated; text: qsTr("Partial listing"); color: Style.muted }
                Item { Layout.fillWidth: true }
                ImButtonRed { objectName: "closeContents"; text: qsTr("CLOSE"); onClicked: contents.close() }
            }
        }
    }
}
