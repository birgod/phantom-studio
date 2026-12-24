import QtQuick
import PhantomEditor

// The bar down the window's left edge: one button per workbench, the one in
// front marked, one more to make another, and the settings at the foot. One
// that needs a project cannot be chosen without one. Those of docked panels
// have a menu on the right button.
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
                // (By character, not by UTF-16 unit.)
                letter: (Array.from(modelData.title)[0] || "").toUpperCase()
                current: modelData.id === editorState.currentWorkbench
                available: modelData.enabled
                tip: modelData.enabled ? modelData.title
                                       : qsTr("%1 (open a project first)").arg(modelData.title)
                onClicked: editorState.requestWorkbench(modelData.id)
                onMenuRequested: if (modelData.docked) editorState.requestWorkbenchMenu(modelData.id)
            }
        }

        BarButton {
            icon: "plus"
            available: editorState.projectOpen
            tip: available ? qsTr("New workbench arranged like this")
                           : qsTr("New workbench (open a project first)")
            onClicked: editorState.requestNewWorkbench()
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
        // Without an icon, the letter.
        property string icon
        property string letter
        property string tip
        property bool current: false
        property bool available: true
        readonly property color ink: !available ? theme.color.textDisabled
                                   : current || mouse.containsMouse ? theme.color.iconActive
                                   : theme.color.icon
        signal clicked()
        signal menuRequested()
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
            visible: button.icon !== ""
            anchors.centerIn: parent
            sourceSize: Qt.size(20, 20)
            source: button.icon !== "" ? "image://phicon/" + button.icon + "?color="
                              + encodeURIComponent(button.ink)
                            : ""
        }
        Text {
            visible: button.icon === ""
            anchors.centerIn: parent
            text: button.letter
            color: button.ink
            font.pixelSize: 16
            font.weight: Font.DemiBold
        }
        // A native tip beside the bar: a QML one would be squeezed into the
        // bar's width. Not Item.enabled: a disabled item gets no hover, and
        // the tip is where it says why it cannot be chosen.
        MouseArea {
            id: mouse
            anchors.fill: parent
            hoverEnabled: true
            acceptedButtons: Qt.LeftButton | Qt.RightButton
            onClicked: event => {
                if (event.button === Qt.RightButton)
                    button.menuRequested()
                else if (button.available)
                    button.clicked()
            }
            onContainsMouseChanged: editor.showToolTip(button, containsMouse ? button.tip : "")
        }
    }
}
