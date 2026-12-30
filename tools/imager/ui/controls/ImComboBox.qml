pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import "."

ComboBox {
    id: control
    font.pixelSize: 14
    leftPadding: 12
    rightPadding: 32
    background: Rectangle {
        radius: 4
        color: "white"
        border.color: control.activeFocus ? Style.raspberryRed : Style.line
    }
    contentItem: LabelText {
        text: control.displayText
        font: control.font
        color: control.enabled ? Style.ink : Style.muted
        elide: Text.ElideMiddle
    }
    delegate: ItemDelegate {
        id: option
        required property int index
        width: control.width - 2
        implicitHeight: 38
        leftPadding: 12
        highlighted: control.highlightedIndex === index
        hoverEnabled: true
        contentItem: LabelText {
            text: control.textAt(option.index)
            font: control.font
            color: Style.ink
            elide: Text.ElideMiddle
        }
        background: Rectangle {
            color: option.highlighted || option.hovered ? "#bed0e9" :
                   option.index === control.currentIndex ? "#edf3fb" : "white"
        }
    }
}
