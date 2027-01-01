pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts
import "controls"

ColumnLayout {
    id: options
    required property var backend
    required property string action
    readonly property bool image: action === "build-image"
    readonly property bool ready: destination.text.trim().length > 0
    readonly property string outputName: destination.text.trim()
    property alias archive: ipsw.text
    property string folder
    spacing: 12

    function prepare(resetOutput) {
        if (resetOutput || !destination.text) {
            const file = backend.suggest(action)
            folder = file.folder
            destination.text = file.name
        }
    }
    LabelText {
        text: options.image ? qsTr("Save disk image") : qsTr("Save Pi update")
        font.pixelSize: 23
        font.weight: Font.Bold
        Layout.bottomMargin: 12
    }
    LabelText { text: qsTr("File name"); font.weight: Font.DemiBold }
    ImTextField {
        id: destination
        objectName: "destination"
        Layout.fillWidth: true
        Accessible.name: qsTr("File name")
        placeholderText: options.image ? "Pectin-26B131.img.xz" : "Pectin-26B131.update.tar.gz"
    }
    RowLayout {
        Layout.fillWidth: true
        LabelText {
            Layout.fillWidth: true
            Layout.minimumWidth: 0
            elide: Text.ElideMiddle
            color: Style.muted
            text: options.folder
        }
        ImButton {
            text: qsTr("CHANGE FOLDER")
            onClicked: {
                const dir = options.backend.browse("directory", options.folder)
                if (dir) options.folder = dir
            }
        }
    }
    Rectangle { Layout.fillWidth: true; implicitHeight: 1; color: Style.line; Layout.topMargin: 8 }
    LabelText { text: qsTr("macOS installer"); font.weight: Font.DemiBold; Layout.topMargin: 8 }
    RowLayout {
        Layout.fillWidth: true
        ImTextField {
            id: ipsw
            objectName: "ipsw"
            Accessible.name: qsTr("Local IPSW")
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
    Item { Layout.fillHeight: true }
}
