import QtQuick
import QtQuick.Controls.impl
import QtQuick.Templates as T
import Phantom

T.TextField {
    id: control

    implicitWidth: Math.max(implicitBackgroundWidth + leftInset + rightInset,
                            contentWidth + leftPadding + rightPadding)
    implicitHeight: Math.max(implicitBackgroundHeight + topInset + bottomInset,
                             contentHeight + topPadding + bottomPadding,
                             placeholder.implicitHeight + topPadding + bottomPadding)
    padding: Theme.metric.spacingSmall
    leftPadding: Theme.metric.spacing
    font.pixelSize: Theme.font.size.medium

    color: enabled ? Theme.color.field.text : Theme.color.textDisabled
    selectionColor: Theme.color.selection
    selectedTextColor: Theme.color.selectionText
    placeholderTextColor: Theme.color.field.placeholder
    selectByMouse: true
    verticalAlignment: TextInput.AlignVCenter

    PlaceholderText {
        id: placeholder
        x: control.leftPadding
        y: control.topPadding
        width: control.width - (control.leftPadding + control.rightPadding)
        height: control.height - (control.topPadding + control.bottomPadding)
        text: control.placeholderText
        font: control.font
        color: control.placeholderTextColor
        verticalAlignment: control.verticalAlignment
        visible: !control.length && !control.preeditText
                 && (!control.activeFocus || control.horizontalAlignment !== Qt.AlignHCenter)
        elide: Text.ElideRight
        renderType: control.renderType
    }

    background: Rectangle {
        implicitWidth: 100
        implicitHeight: Theme.metric.controlHeight
        radius: Theme.metric.radius
        color: control.enabled ? Theme.color.field.background
                               : Theme.color.surfaceAlt
        border.color: control.activeFocus ? Theme.color.focusRing
                                          : Theme.color.field.border
    }
}
