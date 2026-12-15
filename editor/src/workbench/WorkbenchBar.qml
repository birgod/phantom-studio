import QtQuick
import PhantomEditor

// The bar down the window's left edge: one button per workbench, the one in
// front marked, and the settings at the foot. One that needs a project cannot
// be chosen without one.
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
            delegate: BarButton {
                required property var modelData
                icon: modelData.icon
                current: modelData.id === editorState.currentWorkbench
                available: modelData.enabled
                tip: modelData.enabled ? modelData.title
                                       : qsTr("%1 (open a project first)").arg(modelData.title)
                onClicked: editorState.requestWorkbench(modelData.id)
            }
        }
    }

    BarButton {
        anchors.bottom: parent.bottom
        anchors.bottomMargin: theme.metric.panel.padding + 2
        anchors.horizontalCenter: parent.horizontalCenter
        icon: "settings"
        tip: qsTr("Settings")
        onClicked: editorState.requestSettings()
    }

    component BarButton: Item {
        id: button
        property string icon
        property string tip
        property bool current: false
        property bool available: true
        signal clicked()
        width: 36
        height: 36

        Rectangle {
            anchors.fill: parent
            radius: theme.metric.radiusLarge
            color: button.current ? theme.color.tabActive
                 : mouse.containsMouse && button.available ? theme.color.tabHover
                 : "transparent"
        }
        // Marks the one in front along the window's edge.
        Rectangle {
            visible: button.current
            x: -(root.width - button.width) / 2 + 1
            anchors.verticalCenter: parent.verticalCenter
            width: 2
            height: 18
            radius: 1
            color: theme.color.accent
        }
        Image {
            anchors.centerIn: parent
            sourceSize: Qt.size(20, 20)
            source: "image://phicon/" + button.icon + "?color="
                    + encodeURIComponent(!button.available ? theme.color.textDisabled
                                         : button.current || mouse.containsMouse ? theme.color.iconActive
                                         : theme.color.icon)
        }
        // A native tip beside the bar: a QML one would be squeezed into the
        // bar's width. Not Item.enabled: a disabled item gets no hover, and
        // the tip is where it says why it cannot be chosen.
        MouseArea {
            id: mouse
            anchors.fill: parent
            hoverEnabled: true
            onClicked: if (button.available) button.clicked()
            onContainsMouseChanged: editor.showToolTip(button, containsMouse ? button.tip : "")
        }
    }
}
