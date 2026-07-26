import QtQuick
import QtQuick.Controls.impl
import QtQuick.Templates as T
import Phantom

T.TextArea {
    id: control

    implicitWidth: Math.max(implicitBackgroundWidth + leftInset + rightInset,
                            contentWidth + leftPadding + rightPadding)
    implicitHeight: Math.max(implicitBackgroundHeight + topInset + bottomInset,
                             contentHeight + topPadding + bottomPadding,
                             placeholder.implicitHeight + topPadding + bottomPadding)
    padding: Theme.metric.spacing
    font.pixelSize: Theme.font.size.medium

    color: enabled ? Theme.color.field.text : Theme.color.textDisabled
    selectionColor: Theme.color.selection
    selectedTextColor: Theme.color.selectionText
    placeholderTextColor: Theme.color.field.placeholder
    selectByMouse: true

    PlaceholderText {
        id: placeholder
        x: control.leftPadding
        y: control.topPadding
        width: control.width - (control.leftPadding + control.rightPadding)
        height: control.height - (control.topPadding + control.bottomPadding)
        text: control.placeholderText
        font: control.font
        color: control.placeholderTextColor
        visible: !control.length && !control.preeditText
                 && (!control.activeFocus || control.horizontalAlignment !== Qt.AlignHCenter)
        elide: Text.ElideRight
        renderType: control.renderType
    }

    // Transparent: a TextArea is usually inside a ScrollView that already sits
    // on a themed surface. Call sites that want a field look set their own.
    background: Rectangle { color: "transparent" }
}
