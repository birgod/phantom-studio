import QtQuick
import QtQuick.Controls.impl
import QtQuick.Templates as T
import Phantom

T.ItemDelegate {
    id: control

    implicitWidth: Math.max(implicitBackgroundWidth + leftInset + rightInset,
                            implicitContentWidth + leftPadding + rightPadding)
    implicitHeight: Math.max(implicitBackgroundHeight + topInset + bottomInset,
                             implicitContentHeight + topPadding + bottomPadding)
    padding: Theme.metric.spacingSmall
    horizontalPadding: Theme.metric.spacingLarge
    spacing: Theme.metric.spacingSmall
    font.pixelSize: Theme.font.size.small
    icon.width: 16
    icon.height: 16
    icon.color: control.enabled ? Theme.color.text : Theme.color.textDisabled

    contentItem: IconLabel {
        spacing: control.spacing
        mirrored: control.mirrored
        display: control.display
        alignment: Qt.AlignLeft | Qt.AlignVCenter
        icon: control.icon
        text: control.text
        font: control.font
        color: control.enabled ? Theme.color.text : Theme.color.textDisabled
    }

    background: Rectangle {
        implicitHeight: Theme.metric.controlHeight
        color: control.down || control.highlighted ? Theme.color.selection
             : control.hovered ? Theme.color.rowHover
             : "transparent"
    }
}
