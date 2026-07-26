import QtQuick
import QtQuick.Controls.impl
import QtQuick.Templates as T
import Phantom

T.MenuItem {
    id: control

    implicitWidth: Math.max(implicitBackgroundWidth + leftInset + rightInset,
                            implicitContentWidth + leftPadding + rightPadding)
    implicitHeight: Math.max(implicitBackgroundHeight + topInset + bottomInset,
                             implicitContentHeight + topPadding + bottomPadding,
                             implicitIndicatorHeight + topPadding + bottomPadding)
    padding: Theme.metric.spacingSmall
    horizontalPadding: Theme.metric.spacingLarge
    spacing: Theme.metric.spacingSmall
    font.pixelSize: Theme.font.size.normal
    icon.width: 16
    icon.height: 16
    icon.color: control.enabled ? Theme.color.text : Theme.color.textDisabled

    contentItem: IconLabel {
        readonly property real indicatorPadding:
            control.checkable && control.indicator
            ? control.indicator.width + control.spacing : 0
        leftPadding: !control.mirrored ? indicatorPadding : 0
        rightPadding: control.mirrored ? indicatorPadding : 0
        spacing: control.spacing
        mirrored: control.mirrored
        display: control.display
        alignment: Qt.AlignLeft | Qt.AlignVCenter
        icon: control.icon
        text: control.text
        font: control.font
        color: control.enabled ? Theme.color.text : Theme.color.textDisabled
    }

    indicator: Rectangle {
        x: control.mirrored ? control.width - width - control.rightPadding
                            : control.leftPadding
        y: control.topPadding + (control.availableHeight - height) / 2
        implicitWidth: 12
        implicitHeight: 12
        radius: Theme.metric.radiusSmall
        visible: control.checkable
        color: control.checked ? Theme.color.accent : "transparent"
        border.color: control.checked ? Theme.color.accent
                                      : Theme.color.control.border
    }

    background: Rectangle {
        implicitWidth: 160
        implicitHeight: Theme.metric.controlHeight
        radius: Theme.metric.radiusSmall
        color: control.highlighted ? Theme.color.selection : "transparent"
    }
}
