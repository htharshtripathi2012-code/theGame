import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

ApplicationWindow {
    id: win
    width: 1000
    height: 680
    minimumWidth: 720
    minimumHeight: 560
    visible: true
    title: qsTr("Bingo Caller")
    color: theme.background

    Material.theme: theme.light ? Material.Light : Material.Dark
    Material.accent: theme.accent
    Material.background: theme.background
    Material.foreground: theme.foreground

    readonly property bool rightToLeft: Qt.application.layoutDirection === Qt.RightToLeft
    readonly property var displayUrls: lookScreenshot
                                       ? ["http://bingo.example:" + backend.serverPort]
                                       : backend.clientUrls

    Shortcut {
        sequence: "?"
        enabled: !quitDialog.opened
        onActivated: help.opened ? help.close() : help.open()
    }
    Shortcut {
        sequence: "Ctrl+Return"
        enabled: !backend.sessionStarted
        onActivated: backend.startSession(minimum.value, maximum.value, callFormat.currentIndex === 1,
                                         adminPinInput.text)
    }
    Shortcut {
        sequence: "Q"
        onActivated: backend.sessionStarted ? quitDialog.open() : Qt.quit()
    }
    Shortcut {
        sequence: "Space"
        enabled: backend.sessionStarted && !quitDialog.opened
        onActivated: backend.drawNumber()
    }

    Item {
        anchors.fill: parent
        LayoutMirroring.enabled: win.rightToLeft
        LayoutMirroring.childrenInherit: true

        Item {
            anchors.fill: parent
            visible: !backend.sessionStarted

            ColumnLayout {
                anchors.centerIn: parent
                width: Math.min(parent.width - 64, 560)
                spacing: 20

                Label {
                    Layout.fillWidth: true
                    text: qsTr("Game setup")
                    font.pixelSize: 32
                    font.bold: true
                }
                Label {
                    Layout.fillWidth: true
                    text: qsTr("Choose the range and call style, and set an admin PIN. Player cards use the standard 1 to 75 range.")
                    wrapMode: Text.Wrap
                    color: theme.colors.muted || theme.foreground
                }

                Label {
                    Layout.fillWidth: true
                    text: qsTr("Number range")
                    font.bold: true
                }
                RowLayout {
                    Layout.fillWidth: true
                    spacing: 16
                    ColumnLayout {
                        Layout.fillWidth: true
                        Label { text: qsTr("From") }
                        SpinBox {
                            id: minimum
                            objectName: "minimum"
                            Layout.fillWidth: true
                            from: 1
                            to: 999
                            value: 1
                            editable: true
                            Material.roundedScale: theme.radius
                        }
                    }
                    ColumnLayout {
                        Layout.fillWidth: true
                        Label { text: qsTr("To") }
                        SpinBox {
                            id: maximum
                            objectName: "maximum"
                            Layout.fillWidth: true
                            from: 1
                            to: 999
                            value: 75
                            editable: true
                            Material.roundedScale: theme.radius
                        }
                    }
                }

                Label {
                    Layout.fillWidth: true
                    text: qsTr("Call format")
                    font.bold: true
                }
                ComboBox {
                    id: callFormat
                    objectName: "callFormat"
                    Layout.fillWidth: true
                    currentIndex: lookScreenshot ? 1 : 0
                    model: [qsTr("Numbers only"), qsTr("B-I-N-G-O letters")]
                    Material.roundedScale: theme.radius
                }

                TextField {
                    id: adminPinInput
                    objectName: "adminPinInput"
                    Layout.fillWidth: true
                    echoMode: TextInput.Password
                    maximumLength: 64
                    placeholderText: qsTr("Admin PIN (1 to 64 characters)")
                    Material.roundedScale: theme.radius
                }
                Label {
                    Layout.fillWidth: true
                    text: qsTr("Player cards and automatic bingo checks require the 1 to 75 range.")
                    wrapMode: Text.Wrap
                    color: theme.colors.muted || theme.foreground
                }

                Label {
                    Layout.fillWidth: true
                    visible: backend.error.length > 0
                    text: qsTr("Could not start the game: %1").arg(backend.error)
                    color: theme.colors.red || theme.foreground
                    wrapMode: Text.Wrap
                }

                Button {
                    id: startButton
                    objectName: "startButton"
                    Layout.fillWidth: true
                    text: qsTr("Start game and host page")
                    highlighted: true
                    Material.roundedScale: theme.radius
                    onClicked: backend.startSession(minimum.value, maximum.value, callFormat.currentIndex === 1,
                                                   adminPinInput.text)
                    contentItem: Label {
                        text: startButton.text
                        font: startButton.font
                        color: theme.accentForeground
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                    }
                }
            }
        }

        RowLayout {
            anchors.fill: parent
            visible: backend.sessionStarted
            spacing: 0

            Rectangle {
                Layout.preferredWidth: 350
                Layout.fillHeight: true
                color: theme.colors.lighter_background || theme.background

                ColumnLayout {
                    anchors.fill: parent
                    anchors.margins: 20
                    spacing: 12

                    Label {
                        Layout.fillWidth: true
                        text: qsTr("TV page")
                        font.pixelSize: 20
                        font.bold: true
                    }
                    Label {
                        Layout.fillWidth: true
                        text: qsTr("The TV page shows the current number and is public to anyone with the link.")
                        wrapMode: Text.Wrap
                        color: theme.colors.muted || theme.foreground
                    }
                    Repeater {
                        model: win.displayUrls
                        delegate: Label {
                            required property string modelData
                            Layout.fillWidth: true
                            text: "<a href=\"" + modelData + "\">" + modelData + "</a>"
                            color: theme.accent
                            wrapMode: Text.WrapAnywhere
                            textFormat: Text.RichText
                            onLinkActivated: Qt.openUrlExternally(link)
                        }
                    }

                    Label {
                        Layout.fillWidth: true
                        visible: backend.playerCardsAvailable
                        text: qsTr("Player page")
                        font.pixelSize: 20
                        font.bold: true
                    }
                    Label {
                        Layout.fillWidth: true
                        visible: backend.playerCardsAvailable
                        text: qsTr("Players get private cards to mark. Their page does not show called numbers.")
                        wrapMode: Text.Wrap
                        color: theme.colors.muted || theme.foreground
                    }
                    Repeater {
                        visible: backend.playerCardsAvailable
                        model: backend.playerCardsAvailable ? win.displayUrls : []
                        delegate: Label {
                            required property string modelData
                            Layout.fillWidth: true
                            text: "<a href=\"" + modelData + "/play\">" + modelData + "/play</a>"
                            color: theme.accent
                            wrapMode: Text.WrapAnywhere
                            textFormat: Text.RichText
                            onLinkActivated: Qt.openUrlExternally(link)
                        }
                    }

                    Label {
                        Layout.fillWidth: true
                        text: qsTr("Admin page")
                        font.pixelSize: 20
                        font.bold: true
                    }
                    Label {
                        Layout.fillWidth: true
                        text: qsTr("The admin page shows the draw history, player claims, and automatic verification. It requires the admin PIN.")
                        wrapMode: Text.Wrap
                        color: theme.colors.muted || theme.foreground
                    }
                    Repeater {
                        model: win.displayUrls
                        delegate: Label {
                            required property string modelData
                            Layout.fillWidth: true
                            text: "<a href=\"" + modelData + "/admin\">" + modelData + "/admin</a>"
                            color: theme.accent
                            wrapMode: Text.WrapAnywhere
                            textFormat: Text.RichText
                            onLinkActivated: Qt.openUrlExternally(link)
                        }
                    }
                    Label {
                        Layout.fillWidth: true
                        text: qsTr("Share the admin PIN only with people managing the game. The TV page is public.")
                        wrapMode: Text.Wrap
                        color: theme.colors.muted || theme.foreground
                    }
                    Label {
                        Layout.fillWidth: true
                        text: adminPinInput.text.length > 0
                              ? qsTr("Admin PIN for this game: %1").arg(adminPinInput.text)
                              : qsTr("Use the PIN you set when starting this game.")
                        wrapMode: Text.Wrap
                        font.bold: true
                    }
                }
            }

            ColumnLayout {
                Layout.fillWidth: true
                Layout.fillHeight: true
                Layout.margins: 32
                spacing: 20

                Label {
                    Layout.fillWidth: true
                    text: qsTr("Current number")
                    font.pixelSize: 24
                    font.bold: true
                    horizontalAlignment: Text.AlignHCenter
                }
                Item { Layout.fillHeight: true }
                Label {
                    objectName: "currentNumber"
                    Layout.fillWidth: true
                    text: backend.currentLabel.length > 0 ? backend.currentLabel : qsTr("Ready for the first call")
                    font.pixelSize: backend.currentLabel.length > 0 ? 104 : 34
                    font.bold: true
                    horizontalAlignment: Text.AlignHCenter
                    wrapMode: Text.Wrap
                }
                Label {
                    Layout.fillWidth: true
                    visible: backend.remainingCount === 0
                    text: qsTr("All numbers have been called.")
                    color: theme.colors.muted || theme.foreground
                    horizontalAlignment: Text.AlignHCenter
                }
                Label {
                    Layout.fillWidth: true
                    visible: backend.error.length > 0
                    text: qsTr("Game error: %1").arg(backend.error)
                    color: theme.colors.red || theme.foreground
                    wrapMode: Text.Wrap
                    horizontalAlignment: Text.AlignHCenter
                }
                Item { Layout.fillHeight: true }

                RowLayout {
                    Layout.fillWidth: true
                    spacing: 12
                    Button {
                        id: drawButton
                        objectName: "drawButton"
                        Layout.fillWidth: true
                        text: qsTr("Draw next number")
                        highlighted: true
                        enabled: backend.remainingCount > 0
                        Material.roundedScale: theme.radius
                        onClicked: backend.drawNumber()
                        contentItem: Label {
                            text: drawButton.text
                            font: drawButton.font
                            color: theme.accentForeground
                            horizontalAlignment: Text.AlignHCenter
                            verticalAlignment: Text.AlignVCenter
                        }
                    }
                    Button {
                        objectName: "newGameButton"
                        text: qsTr("New game")
                        Material.roundedScale: theme.radius
                        onClicked: backend.stopSession()
                    }
                }
            }
        }
    }

    Popup {
        id: help
        objectName: "help"
        anchors.centerIn: Overlay.overlay
        modal: true
        focus: true
        padding: 24
        Material.roundedScale: theme.radius
        background: Rectangle {
            color: theme.background
            border.color: theme.colors.selection
            radius: theme.radius
        }

        ColumnLayout {
            spacing: 8
            LayoutMirroring.enabled: win.rightToLeft
            LayoutMirroring.childrenInherit: true
            Repeater {
                model: [
                    { keys: "Space", action: qsTr("Draw the next number") },
                    { keys: "Ctrl+Enter", action: qsTr("Start the game") },
                    { keys: "?", action: qsTr("Show or hide the shortcuts") },
                    { keys: "Q", action: qsTr("Quit") }
                ]
                delegate: RowLayout {
                    required property var modelData
                    spacing: 24
                    Label {
                        Layout.preferredWidth: 64
                        text: modelData.keys
                        color: theme.accent
                        font.bold: true
                    }
                    Label { text: modelData.action }
                }
            }
        }
    }

    Dialog {
        id: quitDialog
        objectName: "quitDialog"
        anchors.centerIn: Overlay.overlay
        modal: true
        focus: true
        title: qsTr("End this game?")
        Material.roundedScale: theme.radius
        background: Rectangle {
            color: theme.background
            border.color: theme.colors.selection
            radius: theme.radius
        }
        standardButtons: Dialog.NoButton
        onAccepted: Qt.quit()

        ColumnLayout {
            Label {
                Layout.preferredWidth: 320
                text: qsTr("The browser pages will stop, but this game's draw and claim history will remain saved.")
                wrapMode: Text.Wrap
            }
        }

        footer: RowLayout {
            LayoutMirroring.enabled: win.rightToLeft
            LayoutMirroring.childrenInherit: true
            Button {
                text: qsTr("Cancel")
                Material.roundedScale: theme.radius
                onClicked: quitDialog.reject()
            }
            Button {
                text: qsTr("Quit")
                highlighted: true
                Material.roundedScale: theme.radius
                onClicked: quitDialog.accept()
            }
        }
    }
}
