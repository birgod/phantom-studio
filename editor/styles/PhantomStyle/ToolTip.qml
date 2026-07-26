import QtQuick
import QtQuick.Templates as T
import Phantom

T.ToolTip {
    id: control

    x: parent ? (parent.width - implicitWidth) / 2 : 0
    y: -implicitHeight - 4
    implicitWidth: Math.max(implicitBackgroundWidth + leftInset + rightInset,
                            contentWidth + leftPadding + rightPadding)
    implicitHeight: Math.max(implicitBackgroundHeight + topInset + bottomInset,
                             contentHeight + topPadding + bottomPadding)
    margins: Theme.metric.spacing
    padding: Theme.metric.spacingSmall
    horizontalPadding: Theme.metric.spacing
    closePolicy: T.Popup.CloseOnEscape | T.Popup.CloseOnPressOutsideParent
                 | T.Popup.CloseOnReleaseOutsideParent

    enter: Transition {
        NumberAnimation { property: "opacity"; from: 0.0; to: 1.0
                          duration: Theme.animations ? 120 : 0 }
    }
    exit: Transition {
        NumberAnimation { property: "opacity"; from: 1.0; to: 0.0
                          duration: Theme.animations ? 120 : 0 }
    }

    contentItem: Text {
        text: control.text
        font.pixelSize: Theme.font.size.small
        color: Theme.color.text
        wrapMode: Text.Wrap
    }

    background: Rectangle {
        color: Theme.color.overlay
        border.color: Theme.color.border
        radius: Theme.metric.radiusSmall
    }
}
