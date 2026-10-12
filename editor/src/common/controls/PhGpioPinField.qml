import QtQuick
import QtQuick.Layouts

// GPIO pin picker: a dropdown of one pin header's pins, chosen through the
// native choice menu (QML popups misposition inside QQuickWidget). The value is
// the logical pin number; the matching label ("GPIO17") is displayed.
//
// `deviceId` says whose pins these are -- two boards number theirs
// independently, so a list that spanned both would offer pins the node cannot
// drive. Empty resolves to the only device there is.
RowLayout {
    id: root
    property string label: ""
    // The panel's label column, when the panel has one: its width, and an
    // edge to drag it by.
    property PhLabelColumn labelColumn: null
    property real labelWidth: labelColumn ? labelColumn.width : 60
    property int value: -1
    property string deviceId: ""
    property var syncKey: null
    property var forceSyncKey: null
    signal commit(int pin)

    function labelFor(number) {
        var pins = editor.listGpioPins(root.deviceId)
        for (var i = 0; i < pins.length; ++i)
            if (pins[i].number === number) return pins[i].label
        return number >= 0 ? ("GPIO" + number) : "(select pin)"
    }

    function browse() {
        var pins = editor.listGpioPins(root.deviceId)
        var labels = []
        for (var i = 0; i < pins.length; ++i) labels.push(pins[i].label)
        if (labels.length === 0) labels = ["(no board)"]
        var current = -1
        for (var j = 0; j < pins.length; ++j)
            if (pins[j].number === root.value) current = j
        editor.showChoiceMenu(labels, current, function(idx) {
            if (idx >= 0 && idx < pins.length) root.commit(pins[idx].number)
        }, fieldRect)
    }

    Layout.fillWidth: true; spacing: 2
    Text { visible: label.length > 0; text: label; color: theme.color.textMuted
           font.pixelSize: theme.font.size.normal; Layout.preferredWidth: root.labelWidth
           PhLabelColumnHandle { column: root.labelColumn } }
    Rectangle {
        id: fieldRect
        Layout.fillWidth: true
        implicitHeight: 24; radius: theme.metric.radiusSmall
        color: theme.color.control.background
        Text {
            anchors { left: parent.left; verticalCenter: parent.verticalCenter; leftMargin: 4 }
            text: root.labelFor(root.value)
            color: theme.color.control.text; font.pixelSize: theme.font.size.small
        }
        Rectangle {
            anchors { right: parent.right; top: parent.top; bottom: parent.bottom; margins: 1 }
            width: 22; radius: 2
            color: browseArea.containsMouse ? theme.color.control.hover : "transparent"
            Image {
                anchors.centerIn: parent
                source: "image://phicon/chevron-down?color=%23999999"
                sourceSize: Qt.size(10, 10)
            }
        }
        MouseArea {
            id: browseArea
            anchors.fill: parent; hoverEnabled: true
            onClicked: root.browse()
        }
    }
}
