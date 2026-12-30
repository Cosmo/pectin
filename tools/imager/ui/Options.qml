pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "controls"

ColumnLayout {
    id: options
    required property var backend
    required property string action
    readonly property bool image: action === "build-image"
    property int driveIndex: -1
    readonly property real maximum: driveIndex >= 0 && driveIndex < media.length ? Number(media[driveIndex].size) : 0
    readonly property bool capped: maximum > 0 && Number(capacity) < maximum
    readonly property bool ready: !image || (!scanning && bytes.text.length > 0)
    property alias capacity: bytes.text
    property alias output: destination.text
    property alias archive: ipsw.text
    property var media: []
    property bool scanning: false
    property string scanError: ""
    property bool manual: false
    property bool advanced: false
    spacing: 10

    function prepare(resetOutput) {
        advanced = !image
        if (resetOutput || !destination.text)
            destination.text = backend.suggest(action, format.currentIndex === 0)
        if (image && !scanning && (resetOutput || (!manual && !media.length))) refresh()
    }
    function refresh() {
        driveIndex = -1
        bytes.clear()
        scanning = true
        scanError = ""
        backend.scan()
    }
    function select(index) {
        driveIndex = index
        manual = index < 0
        bytes.text = manual ? "" : media[index].size
        limit.value = limit.to
        if (manual) bytes.forceActiveFocus()
    }
    Connections {
        target: options.backend
        function onDevices(found, message) {
            options.media = found
            options.scanning = false
            options.scanError = message
            options.manual = found.length === 0
        }
    }
    LabelText {
        Layout.fillWidth: true
        text: options.image ? qsTr("Select your storage device") : qsTr("Save Pi update")
        font.pixelSize: 23
        font.weight: Font.Bold
    }
    ListView {
        id: disk
        objectName: "driveSelector"
        Layout.fillWidth: true
        Layout.fillHeight: true
        Layout.minimumHeight: 66
        visible: options.image
        clip: true
        model: options.media
        currentIndex: options.driveIndex
        boundsBehavior: Flickable.StopAtBounds
        ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }
        delegate: ChoiceRow {
            required property var modelData
            required property int index
            objectName: "drive" + index
            width: disk.width - 12
            artwork: "assets/usb.svg"
            text: modelData.name
            detail: (Number(modelData.size)/1e9).toFixed(2) + " GB"
            selected: options.driveIndex === index
            onClicked: options.select(index)
        }
        LabelText {
            visible: options.scanning || !disk.count
            text: options.scanning ? qsTr("Looking for drives…") : options.scanError ? qsTr("Could not list drives.") : qsTr("No external drives found.")
            color: Style.muted
            anchors.centerIn: parent
        }
    }
    RowLayout {
        visible: options.image
        ImTextField {
            id: bytes
            objectName: "bytes"
            visible: options.manual
            Layout.fillWidth: true
            Layout.minimumWidth: 0
            placeholderText: qsTr("Exact size in bytes")
            inputMethodHints: Qt.ImhDigitsOnly
        }
        ImButton {
            objectName: "manualSize"
            visible: !options.manual
            enabled: !options.scanning
            text: qsTr("ENTER SIZE")
            onClicked: options.select(-1)
        }
        Item { Layout.fillWidth: true; visible: !options.manual }
        ImButton {
            objectName: "imageOptions"
            text: options.advanced ? qsTr("LESS") : qsTr("IMAGE OPTIONS")
            onClicked: options.advanced = !options.advanced
        }
        ImButton { enabled: !options.scanning; text: qsTr("REFRESH"); onClicked: options.refresh() }
    }
    RowLayout {
        visible: options.image && options.maximum > 0
        LabelText { text: "32 GB"; color: Style.muted; visible: limit.enabled }
        Slider {
            id: limit
            objectName: "sizeLimit"
            Accessible.name: qsTr("Export size in GB")
            Layout.fillWidth: true
            from: 32
            to: Math.max(32, Math.ceil(options.maximum / 1e9))
            stepSize: 1
            enabled: to > from
            snapMode: Slider.SnapAlways
            onMoved: bytes.text = String(Math.min(options.maximum, Math.round(value) * 1e9))
        }
        LabelText { text: (Number(bytes.text) / 1e9).toFixed(2) + " GB"; font.weight: Font.DemiBold }
        ImButton { text: qsTr("FULL"); enabled: options.capped; onClicked: options.select(options.driveIndex) }
    }
    LabelText {
        visible: !!text
        Layout.fillWidth: true
        wrapMode: Text.Wrap
        font.pixelSize: 13
        color: "#93510c"
        text: !options.image ? qsTr("Requires the 53baed0 kernel and Metal pair.") :
              options.capped ? qsTr("Export only. Select Full to flash this drive.") :
              Number(bytes.text) > 64e9 ? qsTr("Over 64 GB. Writing and verification may take longer.") : ""
    }
    RowLayout {
        visible: options.image && options.advanced
        LabelText { text: qsTr("Format"); Layout.preferredWidth: 74 }
        ComboBox {
            id: format
            objectName: "formatChoice"
            background: Rectangle { color: "white"; radius: 4; border.color: Style.line }
            Accessible.name: qsTr("Image format")
            Layout.fillWidth: true
            Layout.preferredHeight: 33
            font.pixelSize: 14
            model: [qsTr("Fast flash (.img)"), qsTr("Compressed (.img.xz)")]
            onActivated: index => {
                const name = destination.text.replace(/\.img(\.xz)?$/, "")
                destination.text = name + (index === 0 ? ".img" : ".img.xz")
            }
        }
    }
    RowLayout {
        visible: options.advanced
        LabelText { text: qsTr("Save as"); Layout.preferredWidth: 74 }
        ImTextField {
            id: destination
            objectName: "destination"
            Layout.fillWidth: true
            Layout.minimumWidth: 0
            onTextChanged: if (options.image) format.currentIndex = text.endsWith(".xz") ? 1 : 0
        }
        ImButton {
            text: qsTr("BROWSE")
            onClicked: {
                const file = options.backend.browse(options.action, destination.text)
                if (file) destination.text = file
            }
        }
    }
    RowLayout {
        visible: options.advanced
        LabelText { text: qsTr("IPSW"); Layout.preferredWidth: 74 }
        ImTextField {
            id: ipsw
            objectName: "ipsw"
            Layout.fillWidth: true
            Layout.minimumWidth: 0
            placeholderText: qsTr("Automatic")
        }
        ImButton {
            text: qsTr("BROWSE")
            onClicked: {
                const file = options.backend.browse("ipsw", ipsw.text)
                if (file) ipsw.text = file
            }
        }
    }
    Item { visible: !options.image; Layout.fillHeight: true }
}
