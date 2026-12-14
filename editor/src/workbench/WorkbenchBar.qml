import QtQuick
import PhantomEditor

// The bar down the window's left edge: one button per workbench, the one in
// front marked. One that needs a project cannot be chosen without one.
Rectangle {
    id: root
    color: theme.color.background

    Column {
        anchors.top: parent.top
        anchors.topMargin: theme.metric.panel.padding + 2
        anchors.horizontalCenter: parent.horizontalCenter
        spacing: 4

        Repeater {
            model: editorState.workbenches
            delegate: Item {
                id: entry
                required property var modelData
                readonly property bool current: modelData.id === editorState.currentWorkbench
                width: 36
                height: 36

                Rectangle {
                    anchors.fill: parent
                    radius: theme.metric.radiusLarge
                    color: entry.current ? theme.color.tabActive
                         : mouse.containsMouse && entry.modelData.enabled ? theme.color.tabHover
                         : "transparent"
                }
                // Marks the one in front along the window's edge.
                Rectangle {
                    visible: entry.current
                    x: -(root.width - entry.width) / 2 + 1
                    anchors.verticalCenter: parent.verticalCenter
                    width: 2
                    height: 18
                    radius: 1
                    color: theme.color.accent
                }
                Image {
                    anchors.centerIn: parent
                    sourceSize: Qt.size(20, 20)
                    source: "image://phicon/" + entry.modelData.icon + "?color="
                            + encodeURIComponent(!entry.modelData.enabled ? theme.color.textDisabled
                                                 : entry.current || mouse.containsMouse ? theme.color.iconActive
                                                 : theme.color.icon)
                }
                // A native tip beside the bar: a QML one would be squeezed into
                // the bar's width.
                MouseArea {
                    id: mouse
                    anchors.fill: parent
                    hoverEnabled: true
                    onClicked: if (entry.modelData.enabled)
                                   editorState.requestWorkbench(entry.modelData.id)
                    onContainsMouseChanged: editor.showToolTip(entry, containsMouse
                        ? (entry.modelData.enabled ? entry.modelData.title
                           : qsTr("%1 (open a project first)").arg(entry.modelData.title))
                        : "")
                }
            }
        }
    }
}
