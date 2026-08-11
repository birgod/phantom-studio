import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

Rectangle {
    id: popup

    property var items: []
    property int currentIndex: -1
    property int maximumHeight: 220
    property var applyCompletion: function(item) {}
    property var moveCurrentIndex: function(index) {}

    visible: items.length > 1
    z: 10
    height: Math.min(maximumHeight, completionList.contentHeight + 8)
    color: theme.color.overlay
    border.color: theme.color.borderSubtle
    radius: 4

    function itemKind(item) {
        return item.kind ?? ""
    }

    function itemDetail(item) {
        return item.detail ?? ""
    }

    function itemDisplay(item) {
        const display = item.display ?? ""
        return display.length > 0 ? display : (item.text ?? "")
    }

    function kindLabel(kind) {
        if (kind === "method") return "M"
        if (kind === "property") return "P"
        if (kind === "type") return "T"
        if (kind === "function") return "F"
        if (kind === "enum") return "E"
        if (kind === "module") return "MOD"
        return "S"
    }

    function kindColor(kind) {
        if (kind === "method") return theme.color.completion.method
        if (kind === "property") return theme.color.completion.property
        if (kind === "type") return theme.color.completion.type
        if (kind === "function") return theme.color.completion.function
        if (kind === "enum") return theme.color.completion["enum"]
        if (kind === "module") return theme.color.completion.module
        return theme.color.completion.other
    }

    function positionCurrent() {
        if (currentIndex >= 0)
            completionList.positionViewAtIndex(currentIndex, ListView.Contain)
    }

    onCurrentIndexChanged: positionCurrent()

    ListView {
        id: completionList
        anchors.fill: parent
        anchors.margins: 4
        clip: true
        model: popup.items
        currentIndex: popup.currentIndex

        delegate: Rectangle {
            width: completionList.width
            height: 38
            radius: 3
            color: index === popup.currentIndex ? theme.color.selectionSoft
                 : completionMouse.containsMouse ? theme.color.control.flatPressed
                 : "transparent"

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 6
                anchors.rightMargin: 6
                spacing: 6

                Rectangle {
                    Layout.preferredWidth: popup.itemKind(modelData) === "module" ? 28 : 18
                    Layout.preferredHeight: 16
                    radius: 3
                    color: "transparent"
                    border.color: popup.kindColor(popup.itemKind(modelData))
                    visible: popup.itemKind(modelData).length > 0

                    Text {
                        anchors.centerIn: parent
                        text: popup.kindLabel(popup.itemKind(modelData))
                        color: popup.kindColor(popup.itemKind(modelData))
                        font.pixelSize: theme.font.size.tiny
                        font.bold: true
                    }
                }

                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: 1

                    Text {
                        Layout.fillWidth: true
                        text: popup.itemDisplay(modelData)
                        color: theme.color.textStrong
                        font.pixelSize: theme.font.size.normal
                        font.family: "monospace"
                        elide: Text.ElideRight
                    }

                    Text {
                        Layout.fillWidth: true
                        text: popup.itemDetail(modelData)
                        color: theme.color.textFaint
                        font.pixelSize: theme.font.size.small
                        font.family: "monospace"
                        elide: Text.ElideRight
                        visible: popup.itemDetail(modelData).length > 0
                    }
                }
            }

            MouseArea {
                id: completionMouse
                anchors.fill: parent
                hoverEnabled: true
                onEntered: popup.moveCurrentIndex(index)
                onClicked: popup.applyCompletion(modelData)
            }
        }
    }
}
