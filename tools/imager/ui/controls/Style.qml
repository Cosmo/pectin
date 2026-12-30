// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2025 Raspberry Pi Ltd
// Adapted from src/Style.qml for Pectin Imager. Use host fonts and the Pectin palette.
pragma Singleton
import QtQuick

QtObject {
    readonly property string fontFamily: Qt.application.font.family
    readonly property real fontSizeSm: Qt.platform.os === "osx" ? 13 : 10
    readonly property real fontSizeInput: fontSizeSm
    readonly property color ink: "#101318"
    readonly property color muted: "#5c6575"
    readonly property color line: "#d6dce3"
    readonly property color raspberryRed: "#b61940"
    readonly property color tint: "#fff4f6"
    readonly property color green: "#177155"
    readonly property color buttonBackgroundColor: "white"
    readonly property color buttonForegroundColor: raspberryRed
    readonly property color buttonFocusedBackgroundColor: "#eceef3"
    readonly property color buttonHoveredBackgroundColor: "#f5f6f8"
    readonly property color button2BackgroundColor: raspberryRed
    readonly property color button2ForegroundColor: "white"
    readonly property color button2FocusedBackgroundColor: "#8e0f31"
    readonly property color button2HoveredBackgroundColor: "#991034"
    readonly property color popupBorderColor: line
    readonly property int buttonWidthMinimum: 86
}
