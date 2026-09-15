import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "../common/controls"

Rectangle {
    color: theme.color.background

    // Icon button for the toolbar. `on` tints the icon; off dims it, so a
    // toggle's state reads without a pressed background.
    component IconButton: PhToolButton {
        id: button
        property string iconName
        property color iconColor: theme.color.iconActive
        property bool on: true
        property int badge: -1

        implicitHeight: 24
        leftPadding: 5
        rightPadding: 5
        ToolTip.visible: hovered && ToolTip.text.length > 0
        ToolTip.delay: 500

        contentItem: Row {
            spacing: 4
            Image {
                anchors.verticalCenter: parent.verticalCenter
                width: 14; height: 14
                sourceSize.width: 14; sourceSize.height: 14
                smooth: true
                source: "image://phicon/" + button.iconName + "?color="
                        + encodeURIComponent(button.on ? button.iconColor
                                                       : theme.color.textDisabled)
            }
            Text {
                visible: button.badge >= 0
                anchors.verticalCenter: parent.verticalCenter
                text: button.badge > 999 ? "999+" : button.badge
                color: button.on ? theme.color.text : theme.color.textDisabled
                font.pixelSize: theme.font.size.small
            }
        }
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 4
        spacing: 4

        RowLayout {
            Layout.fillWidth: true
            spacing: 2

            IconButton {
                iconName: "clear-all"
                ToolTip.text: "Clear"
                onClicked: logModel.clear()
            }

            IconButton {
                iconName: "stack-2"
                checkable: true
                checked: logModel.collapse
                on: checked
                ToolTip.text: "Collapse identical entries"
                onToggled: logModel.collapse = checked
            }

            PhTextField {
                Layout.fillWidth: true
                Layout.leftMargin: 4
                Layout.rightMargin: 4
                implicitHeight: 24
                placeholderText: "Filter"
                rightPadding: 24
                onTextChanged: logModel.filterText = text
                Keys.onEscapePressed: clear()

                Image {
                    anchors.right: parent.right
                    anchors.rightMargin: 6
                    anchors.verticalCenter: parent.verticalCenter
                    width: 14; height: 14
                    sourceSize.width: 14; sourceSize.height: 14
                    smooth: true
                    source: "image://phicon/search?color="
                            + encodeURIComponent(theme.color.textFaint)
                }
            }

            IconButton {
                iconName: "info-circle"
                iconColor: theme.color.log.info
                on: logModel.showInfo
                badge: logModel.infoCount
                ToolTip.text: "Show messages"
                onClicked: logModel.showInfo = !logModel.showInfo
            }

            IconButton {
                iconName: "alert-triangle"
                iconColor: theme.color.log.warn
                on: logModel.showWarnings
                badge: logModel.warningCount
                ToolTip.text: "Show warnings"
                onClicked: logModel.showWarnings = !logModel.showWarnings
            }

            IconButton {
                iconName: "circle-x"
                iconColor: theme.color.log.error
                on: logModel.showErrors
                badge: logModel.errorCount
                ToolTip.text: "Show errors"
                onClicked: logModel.showErrors = !logModel.showErrors
            }
        }

        ListView {
            id: logList
            Layout.fillWidth: true
            Layout.fillHeight: true
            model: logModel
            clip: true
            spacing: 1
            activeFocusOnTab: true

            // Tail-follow: keep showing the newest entry while pinned to the
            // bottom; once the user scrolls up, stay there until they scroll
            // back down. followTail is only re-evaluated on user-driven motion
            // so appending new rows never breaks the user's chosen position.
            property bool followTail: true
            function syncFollow() { followTail = atYEnd }

            onMovementEnded: syncFollow()
            onContentYChanged: if (moving || vScroll.pressed) syncFollow()
            onCountChanged: if (followTail) Qt.callLater(positionViewAtEnd)
            Component.onCompleted: positionViewAtEnd()

            Keys.onPressed: event => {
                if (event.matches(StandardKey.Copy)) {
                    logModel.copySelection()
                    event.accepted = true
                } else if (event.matches(StandardKey.SelectAll)) {
                    logModel.selectAll()
                    event.accepted = true
                }
            }

            delegate: Rectangle {
                id: row
                required property int index
                required property string time
                required property string message
                required property string levelColor
                required property int repeat
                required property bool selected

                width: logList.width
                height: logText.implicitHeight + 6
                color: selected ? theme.color.selection
                     : index % 2 === 0 ? theme.color.background
                     : theme.color.rowStripeDark

                MouseArea {
                    anchors.fill: parent
                    acceptedButtons: Qt.LeftButton | Qt.RightButton
                    onPressed: mouse => {
                        logList.forceActiveFocus()
                        if (mouse.button === Qt.RightButton)
                            logModel.showContextMenu(row.index)
                        else
                            logModel.select(row.index, mouse.modifiers)
                    }
                }

                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: 6
                    anchors.rightMargin: 6
                    anchors.topMargin: 3
                    anchors.bottomMargin: 3
                    spacing: 8

                    Text {
                        text: row.time
                        color: theme.color.textDisabled
                        font.pixelSize: theme.font.size.small
                        font.family: "monospace"
                        Layout.preferredWidth: 60
                        Layout.alignment: Qt.AlignTop
                    }

                    Text {
                        id: logText
                        text: row.message
                        textFormat: Text.PlainText
                        color: row.levelColor
                        font.pixelSize: theme.font.size.normal
                        font.family: "monospace"
                        wrapMode: Text.WordWrap
                        Layout.fillWidth: true
                    }

                    // Occurrence count of a collapsed row.
                    Rectangle {
                        visible: row.repeat > 1
                        Layout.alignment: Qt.AlignTop
                        implicitWidth: Math.max(implicitHeight, repeatText.implicitWidth + 10)
                        implicitHeight: repeatText.implicitHeight + 2
                        radius: implicitHeight / 2
                        color: theme.color.control.background

                        Text {
                            id: repeatText
                            anchors.centerIn: parent
                            text: row.repeat
                            color: theme.color.text
                            font.pixelSize: theme.font.size.small
                        }
                    }
                }
            }

            ScrollBar.vertical: PhScrollBar {
                id: vScroll
                onPressedChanged: if (!pressed) logList.syncFollow()
            }
        }
    }

    // Filtering or collapsing resets the model, which drops the scroll position.
    Connections {
        target: logModel
        function onModelReset() {
            if (logList.followTail)
                Qt.callLater(logList.positionViewAtEnd)
        }
    }
}
