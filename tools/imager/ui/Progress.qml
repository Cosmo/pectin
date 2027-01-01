pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "controls"

ColumnLayout {
    id: progress
    objectName: "progress"
    required property var backend
    required property bool image
    required property bool boot
    required property bool busy
    property string action: ""
    property bool success: false
    property string result: ""
    property string phase: ""
    property bool expanded: false
    spacing: 16

    function reset(tool) {
        phase = qsTr("Preparing the workspace…")
        action = tool
        success = false
        result = ""
        expanded = tool === "cache"
        log.clear()
    }
    function message() {
        if (action === "cache") return qsTr("The cache inventory is shown below. No files were removed.")
        if (action === "setup") return qsTr("The build tools are ready.")
        if (action === "download") return qsTr("The restore archive is ready in your downloads folder.")
        if (boot) return qsTr("BOOT package ready.")
        if (!image) return qsTr("The update requires the exact 53baed0 baseline. Check the package on the Pi before installing.")
        return ""
    }
    Connections {
        target: progress.backend
        function onStatus(label) { progress.phase = label }
        function onLog(line) {
            if (log.length > 36000) log.remove(0, log.length - 22000)
            log.append(line)
        }
    }
    Item { visible: !progress.expanded; Layout.fillHeight: true }
    Image {
        Layout.alignment: Qt.AlignHCenter
        visible: !progress.expanded
        source: "assets/pectin.svg"
        sourceSize: Qt.size(82, 82)
    }
    LabelText {
        Layout.fillWidth: true
        horizontalAlignment: progress.expanded ? Text.AlignLeft : Text.AlignHCenter
        font.pixelSize: 28
        font.weight: Font.Bold
        text: progress.busy ? (progress.action ? ({"cache": qsTr("Checking the cache"), "setup": qsTr("Setting up tools"), "download": qsTr("Downloading macOS")})[progress.action] :
              progress.image ? qsTr("Building your disk image") : qsTr("Building your Pi update")) :
              progress.success ? qsTr("Completed") : qsTr("Task stopped")
    }
    LabelText {
        Layout.fillWidth: true
        horizontalAlignment: progress.expanded ? Text.AlignLeft : Text.AlignHCenter
        visible: text.length > 0
        color: progress.busy || progress.success ? Style.muted : Style.raspberryRed
        text: progress.busy ? progress.phase : progress.success ? progress.message() : progress.result
        maximumLineCount: 5
        wrapMode: Text.Wrap
    }
    LabelText {
        visible: progress.success && progress.result.length > 0
        horizontalAlignment: progress.expanded ? Text.AlignLeft : Text.AlignHCenter
        text: progress.result
        Layout.fillWidth: true
        wrapMode: Text.Wrap
        font.weight: Font.DemiBold
    }
    ProgressBar {
        Layout.fillWidth: true
        palette.highlight: Style.raspberryRed
        visible: progress.busy
        indeterminate: progress.busy
    }
    ScrollView {
        id: scroller
        visible: progress.expanded
        Layout.fillWidth: true
        Layout.fillHeight: true
        clip: true
        ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
        background: Rectangle { color: "#152635"; radius: 9 }
        TextArea {
            id: log
            objectName: "buildLog"
            Accessible.name: qsTr("Build log")
            color: "#e9f3f4"
            padding: 16
            font.family: Qt.platform.os === "windows" ? "Consolas" : "monospace"
            font.pixelSize: 14
            readOnly: true
            selectByMouse: true
            wrapMode: TextEdit.Wrap
            textFormat: TextEdit.PlainText
            background: null
        }
    }
    RowLayout {
        Layout.alignment: Qt.AlignHCenter
        ImButton {
            text: progress.expanded ? qsTr("Hide details") : qsTr("Details")
            onClicked: progress.expanded = !progress.expanded
        }
        ImButton {
            visible: progress.success && (!progress.action || progress.action === "download")
            text: qsTr("Open folder")
            onClicked: progress.backend.reveal(progress.action ? "download" : "output")
        }
        ImButton { visible: !progress.busy; text: qsTr("Open log"); onClicked: progress.backend.reveal("log") }
    }
    Item { visible: !progress.expanded; Layout.fillHeight: true }
}
