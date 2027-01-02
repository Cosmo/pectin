pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "controls"

Dialog {
    id: tools
    objectName: "tools"
    required property var backend
    required property bool brew
    signal saved()
    signal requested(string action)
    anchors.centerIn: parent
    modal: true
    width: Math.min(parent.width - 40, 790)
    padding: 24
    background: Rectangle { radius: 14; color: "white" }
    property string problem
    onOpened: {
        problem = ""
        entries.model = backend.folders()
    }
    function apply(action) {
        let paths = {}
        for (let i = 0; i < entries.count; ++i) {
            const row = entries.itemAt(i)
            paths[row.modelData.key] = row.value
        }
        problem = backend.save(paths)
        if (problem) return
        close()
        saved()
        if (action) requested(action)
    }
    contentItem: ColumnLayout {
        spacing: 9
        LabelText { text: qsTr("Tools and storage"); font.pixelSize: 18; font.weight: Font.Bold }
        LabelText {
            Layout.fillWidth: true
            wrapMode: Text.Wrap
            font.pixelSize: 14
            text: qsTr("CLI and desktop folders")
            color: Style.muted
        }
        Repeater {
            id: entries
            RowLayout {
                id: row
                required property var modelData
                readonly property string value: field.value
                Layout.fillWidth: true
                spacing: 10
                LabelText { text: row.modelData.label; Layout.preferredWidth: 142; font.pixelSize: 14 }
                ImTextField {
                    id: field
                    Layout.fillWidth: true
                    text: row.modelData.path
                    placeholderText: row.modelData.label
                    trimWhitespace: true
                }
                ImButton {
                    text: qsTr("Browse")
                    accessibleDescription: row.modelData.label
                    onClicked: {
                        const result = tools.backend.browse("directory", field.value)
                        if (result) field.text = result
                    }
                }
            }
        }
        LabelText {
            Layout.fillWidth: true
            wrapMode: Text.Wrap
            font.pixelSize: 13
            color: tools.problem ? Style.raspberryRed : Style.muted
            text: tools.problem || (tools.brew ? qsTr("Setup can add missing Homebrew formulas. Running a tool saves these paths.")
                                              : qsTr("Running a tool saves your changes."))
        }
        RowLayout {
            spacing: 8
            ImButton { text: qsTr("Set up tools"); onClicked: tools.apply("setup") }
            ImButton { text: qsTr("Download IPSW"); onClicked: tools.apply("download") }
            ImButton { objectName: "viewCache"; text: qsTr("View cache"); onClicked: tools.apply("cache") }
            Item { Layout.fillWidth: true }
            ImButton { text: qsTr("Cancel"); onClicked: tools.close() }
            ImButtonRed { text: qsTr("Save"); onClicked: tools.apply("") }
        }
    }
}
