import QtQuick
import QtQuick.Controls.impl
import QtQuick.Templates as T
import Phantom

// Flat by default: sits on the panel until hovered.
T.ToolButton {
    id: control

    implicitWidth: Math.max(implicitBackgroundWidth + leftInset + rightInset,
                            implicitContentWidth + leftPadding + rightPadding)
    implicitHeight: Math.max(implicitBackgroundHeight + topInset + bottomInset,
                             implicitContentHeight + topPadding + bottomPadding)
    padding: Theme.metric.spacingSmall
    spacing: Theme.metric.spacingSmall
    font.pixelSize: Theme.font.size.small

    icon.width: 16
    icon.height: 16
    icon.color: control.enabled ? Theme.color.control.flatText
                                : Theme.color.control.textDisabled

    contentItem: IconLabel {
        spacing: control.spacing
        mirrored: control.mirrored
        display: control.display
        icon: control.icon
        text: control.text
        font: control.font
        color: control.enabled ? Theme.color.control.flatText
                               : Theme.color.control.textDisabled
    }

    background: Rectangle {
        implicitWidth: Theme.metric.controlHeight
        implicitHeight: Theme.metric.controlHeight
        radius: Theme.metric.radius
        color: control.down ? Theme.color.control.flatPressed
             : control.checked ? Theme.color.control.flatChecked
             : control.hovered && control.enabled ? Theme.color.control.flatHover
             : "transparent"
    }
}
