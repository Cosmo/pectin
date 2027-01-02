pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "controls"

ColumnLayout {
    id: page
    required property var backend
    property bool remote: false
    readonly property string loginName: username.value
    readonly property bool remoteLogin: ssh.checked
    readonly property bool empty: !loginName && !password.value && !repeat.value
    // Match the local Prepare short name rules. Prepare validates the final record.
    readonly property bool reserved: ["root", "daemon", "nobody", "guest"].includes(loginName)
    readonly property bool validName: !reserved && /^[a-z][a-z0-9_]{0,30}$/.test(loginName)
    readonly property bool mismatch: !!repeat.value && password.value !== repeat.value
    readonly property bool ready: empty || (validName && !!password.value && password.value === repeat.value)
    signal proceed()
    signal edited()
    spacing: 8

    function clearPrivate() {
        username.clear()
        password.clear()
        repeat.clear()
        ssh.checked = false
        key.clear()
        remote = false
    }
    function personalise() {
        return backend.personalise(loginName, password.value, repeat.value, remoteLogin,
                                   loginName && remoteLogin ? key.value : "")
    }

    component FormField: ImTextField {
        id: field
        required property string prompt
        Layout.fillWidth: true
        Layout.minimumWidth: 0
        implicitHeight: 44
        font.pixelSize: 15
        readonly property bool floating: activeFocus || !!text
        placeholderText: floating ? "" : prompt
        placeholderTextColor: "#818893"
        Accessible.name: prompt
        leftPadding: 12
        rightPadding: 12
        background: Rectangle {
            radius: 4
            border.color: field.activeFocus ? Style.raspberryRed : "#a4a4a4"
            border.width: field.activeFocus ? 2 : 1
            Rectangle {
                visible: field.floating
                x: 8
                y: -height / 2
                width: caption.implicitWidth + 8
                height: caption.implicitHeight
                color: "white"
                LabelText {
                    id: caption
                    anchors.centerIn: parent
                    font.pixelSize: 12
                    color: field.activeFocus ? Style.raspberryRed : Style.muted
                    text: field.prompt
                }
            }
        }
    }

    LabelText {
        Layout.fillWidth: true
        text: page.remote ? qsTr("Customisation: Remote access") : qsTr("Customisation: Choose username")
        font.pixelSize: 23
        font.weight: Font.Bold
        wrapMode: Text.Wrap
    }
    LabelText {
        Layout.fillWidth: true
        wrapMode: Text.Wrap
        text: page.remote ? qsTr("Connect to your Raspberry Pi over SSH") : qsTr("Create a macOS administrator account")
    }
    Item { Layout.fillHeight: true }
    ColumnLayout {
        visible: !page.remote
        Layout.fillWidth: true
        Layout.leftMargin: 16
        Layout.rightMargin: 16
        spacing: 15
        GridLayout {
            Layout.fillWidth: true
            columns: 2
            columnSpacing: 22
            rowSpacing: 15
            LabelText { text: qsTr("Username:") }
            FormField {
                id: username
                objectName: "accountName"
                prompt: qsTr("Enter your username")
                trimWhitespace: true
                onValueChanged: key.clear()
                onAccepted: password.forceActiveFocus()
            }
            LabelText { text: qsTr("Password:") }
            FormField {
                id: password
                objectName: "accountPassword"
                echoMode: TextInput.Password
                prompt: qsTr("Enter password")
                onAccepted: repeat.forceActiveFocus()
            }
            LabelText { text: qsTr("Confirm password:") }
            FormField {
                id: repeat
                objectName: "accountRepeat"
                echoMode: TextInput.Password
                prompt: qsTr("Re-enter password")
                onAccepted: if (page.ready) page.proceed()
            }
        }
        LabelText {
            objectName: "userHint"
            Layout.fillWidth: true
            Layout.preferredHeight: 36
            verticalAlignment: Text.AlignTop
            font.pixelSize: 13
            wrapMode: Text.Wrap
            color: !page.empty && (!page.validName || page.mismatch) ? Style.raspberryRed : Style.ink
            text: page.empty ? qsTr("Leave blank to use Setup Assistant on first boot.")
                  : !page.loginName ? qsTr("Enter a username.")
                  : page.reserved ? qsTr("This username is reserved.")
                  : page.validName && page.mismatch ? qsTr("Passwords do not match.")
                  : qsTr("Start with a lowercase letter. Use lowercase letters, digits or underscores (31 characters max).")
        }
    }
    ColumnLayout {
        visible: page.remote
        Layout.fillWidth: true
        Layout.leftMargin: 16
        Layout.rightMargin: 16
        Layout.preferredHeight: 213
        Layout.fillHeight: false
        spacing: 16
        Switch {
            id: ssh
            objectName: "enableSSH"
            Layout.fillWidth: true
            implicitHeight: 44
            padding: 0
            text: qsTr("Enable SSH")
            contentItem: LabelText {
                text: ssh.text
                font.weight: Font.DemiBold
                rightPadding: 54
            }
            indicator: Rectangle {
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                width: 42
                height: 23
                radius: 12
                color: ssh.checked ? "#1b56aa" : "#e7e7eb"
                border.width: 2
                border.color: ssh.visualFocus ? Style.raspberryRed : ssh.checked ? color : "#75757c"
                Rectangle {
                    width: 15
                    height: 15
                    radius: 8
                    anchors.verticalCenter: parent.verticalCenter
                    x: ssh.checked ? 23 : 4
                    color: ssh.checked ? "white" : "#75757c"
                }
            }
            onToggled: {
                if (!checked) key.clear()
                page.edited()
            }
        }
        LabelText {
            Layout.fillWidth: true
            wrapMode: Text.Wrap
            text: page.loginName ? qsTr("Account: %1").arg(page.loginName)
                                 : qsTr("Create your account in Setup Assistant on first boot.")
        }
        RowLayout {
            visible: ssh.checked && !!page.loginName
            Layout.fillWidth: true
            spacing: 10
            FormField {
                id: key
                objectName: "sshKey"
                prompt: qsTr("Public key (optional)")
                trimWhitespace: true
                onValueChanged: page.edited()
            }
            ImButton {
                objectName: "browseKey"
                text: qsTr("BROWSE")
                onClicked: {
                    const path = page.backend.browse("key", key.value)
                    if (path) key.text = path
                }
            }
        }
        Item { Layout.fillHeight: true }
    }
    Item { Layout.fillHeight: true }
}
