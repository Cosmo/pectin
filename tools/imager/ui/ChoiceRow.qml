pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "controls"

AbstractButton {
    id: row
    required property string artwork
    required property string detail
    property bool selected: false
    implicitHeight: 66
    activeFocusOnTab: true
    Accessible.name: text + ". " + detail
    Accessible.selected: selected
    Keys.onReturnPressed: if (enabled) clicked()
    HoverHandler { enabled: row.enabled; cursorShape: Qt.PointingHandCursor }
    background: Rectangle {
        color: row.selected ? "#bed0e9" : row.enabled && row.hovered ? "#edf3fb" : "transparent"
        border.color: row.activeFocus ? "#3561a1" : "transparent"
    }
    contentItem: RowLayout {
        spacing: 16
        opacity: row.enabled ? 1 : 0.55
        Image {
            Layout.leftMargin: 16
            sourceSize: Qt.size(80, 80)
            Layout.preferredWidth: 37
            Layout.preferredHeight: 37
            fillMode: Image.PreserveAspectFit
            source: row.artwork
        }
        ColumnLayout {
            Layout.fillWidth: true
            Layout.minimumWidth: 0
            Layout.rightMargin: 8
            spacing: 2
            LabelText { Layout.fillWidth: true; text: row.text; font.pixelSize: 15; font.weight: Font.Bold }
            LabelText {
                visible: text.length > 0
                Layout.fillWidth: true
                text: row.detail
                font.pixelSize: 13
                maximumLineCount: 2
                wrapMode: Text.Wrap
            }
        }
    }
}
