import QtQuick
import QtQuick.Layouts
import "../common/controls"

// What this build is. The values come from PhVersion (stamped in by CMake), so
// nothing here spells out a name or a number.
Rectangle {
    id: root

    color: theme.color.background
    implicitWidth: 380
    implicitHeight: 260

    ColumnLayout {
        anchors.centerIn: parent
        anchors.margins: 24
        width: parent.width - 48
        spacing: 10

        Image {
            Layout.alignment: Qt.AlignHCenter
            source: "qrc:/branding/icon.svg"
            sourceSize: Qt.size(96, 96)
            fillMode: Image.PreserveAspectFit
        }

        PhLabel {
            Layout.alignment: Qt.AlignHCenter
            text: about.name
            color: theme.color.textBright
            font.pixelSize: theme.font.size.large
            font.bold: true
        }

        // Version and commit together: one line, and the one line worth
        // pasting into a bug report.
        PhLabel {
            Layout.alignment: Qt.AlignHCenter
            text: about.buildStamp
            color: theme.color.textMuted
            font.pixelSize: theme.font.size.normal
            font.family: theme.font.mono

            TextEdit {
                id: copySource
                visible: false
                text: about.buildStamp
            }
            MouseArea {
                anchors.fill: parent
                cursorShape: Qt.PointingHandCursor
                onClicked: {
                    copySource.selectAll()
                    copySource.copy()
                    copiedHint.show()
                }
            }
        }

        PhLabel {
            id: copiedHint
            Layout.alignment: Qt.AlignHCenter
            text: qsTr("copied")
            color: theme.color.textFaint
            font.pixelSize: theme.font.size.tiny
            opacity: 0
            function show() { hintFade.restart() }
            SequentialAnimation {
                id: hintFade
                NumberAnimation { target: copiedHint; property: "opacity"; to: 1; duration: 80 }
                PauseAnimation { duration: 900 }
                NumberAnimation { target: copiedHint; property: "opacity"; to: 0; duration: 300 }
            }
        }

        Item { Layout.preferredHeight: 4 }

        PhButton {
            Layout.alignment: Qt.AlignHCenter
            text: qsTr("Close")
            onClicked: about.close()
        }
    }
}
