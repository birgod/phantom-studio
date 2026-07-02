import QtQuick
import QtQuick.Layouts

// Unity-style preview footer for PropertiesPanel: collapsible, shown only for
// previewable selections. The viewer component is resolved per previewKind so
// richer per-type viewers (3D orbit, media playback) can slot in later.
Rectangle {
    id: root
    color: "#252526"
    visible: propertyModel.previewKind !== ""
    readonly property bool expanded: propertyModel.previewExpanded
    implicitHeight: visible ? headerRow.height + (expanded ? body.height : 0) + 1 : 0
    height: implicitHeight
    clip: true

    function viewerFor(kind) {
        // image / video / font / audio all show a static frame for now.
        return imageViewer
    }

    Rectangle {
        anchors { left: parent.left; right: parent.right; top: parent.top }
        height: 1; color: "#1a1a1a"
    }

    Item {
        id: headerRow
        anchors { left: parent.left; right: parent.right; top: parent.top; topMargin: 1 }
        height: 24

        RowLayout {
            anchors.fill: parent
            anchors.leftMargin: 8; anchors.rightMargin: 8
            spacing: 6
            Image {
                source: "image://phicon/" + (root.expanded ? "chevron-down" : "chevron-right") + "?color=%23888888"
                sourceSize: Qt.size(12, 12)
            }
            Text { text: "Preview"; color: "#cccccc"; font.pixelSize: 11 }
            Item { Layout.fillWidth: true }
            Text {
                text: propertyModel.previewInfo
                color: "#777777"; font.pixelSize: 10
                elide: Text.ElideMiddle
                Layout.maximumWidth: headerRow.width * 0.6
            }
        }

        MouseArea {
            anchors.fill: parent
            onClicked: propertyModel.previewExpanded = !propertyModel.previewExpanded
        }
    }

    Rectangle {
        id: body
        anchors { left: parent.left; right: parent.right; top: headerRow.bottom }
        height: 200
        visible: root.expanded
        color: "#1e1e1e"

        Loader {
            anchors.fill: parent
            anchors.margins: 8
            sourceComponent: root.viewerFor(propertyModel.previewKind)
        }
    }

    Component {
        id: imageViewer
        Item {
            Image {
                anchors.fill: parent
                source: propertyModel.previewSource
                fillMode: Image.PreserveAspectFit
                asynchronous: true
                smooth: true
                mipmap: true
            }
            Text {
                anchors.centerIn: parent
                visible: propertyModel.previewSource === ""
                text: "Generating…"
                color: "#555555"; font.pixelSize: 11
            }
        }
    }
}
