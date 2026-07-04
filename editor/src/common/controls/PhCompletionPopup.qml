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
    color: "#202020"
    border.color: "#3a3a3a"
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
        if (kind === "method") return "#c586c0"
        if (kind === "property") return "#9cdcfe"
        if (kind === "type") return "#4ec9b0"
        if (kind === "function") return "#dcdcaa"
        if (kind === "enum") return "#b5cea8"
        if (kind === "module") return "#569cd6"
        return "#808080"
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
            color: index === popup.currentIndex ? "#33414a"
                 : completionMouse.containsMouse ? "#333333" : "transparent"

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
                        font.pixelSize: 9
                        font.bold: true
                    }
                }

                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: 1

                    Text {
                        Layout.fillWidth: true
                        text: popup.itemDisplay(modelData)
                        color: "#d4d4d4"
                        font.pixelSize: 11
                        font.family: "monospace"
                        elide: Text.ElideRight
                    }

                    Text {
                        Layout.fillWidth: true
                        text: popup.itemDetail(modelData)
                        color: "#858585"
                        font.pixelSize: 10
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
