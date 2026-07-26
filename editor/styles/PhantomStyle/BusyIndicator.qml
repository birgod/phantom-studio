import QtQuick
import QtQuick.Templates as T
import Phantom

// A rotating three-quarter arc, stroked on a Canvas so it stays correct over
// any background. Honours the theme's `animations` flag for low-power targets.
T.BusyIndicator {
    id: control

    implicitWidth: implicitContentWidth + leftPadding + rightPadding
    implicitHeight: implicitContentHeight + topPadding + bottomPadding
    padding: Theme.metric.spacingSmall

    contentItem: Item {
        implicitWidth: 16
        implicitHeight: 16
        visible: control.running

        Canvas {
            id: arc
            anchors.fill: parent
            onPaint: {
                var ctx = getContext("2d")
                ctx.reset()
                var r = Math.min(width, height) / 2 - 1
                ctx.beginPath()
                ctx.arc(width / 2, height / 2, r, 0, Math.PI * 1.5)
                ctx.lineWidth = 2
                ctx.strokeStyle = Theme.color.accent
                ctx.stroke()
            }
            Connections {
                target: Theme
                function onChanged() { arc.requestPaint() }
            }
            RotationAnimator on rotation {
                running: control.running && control.visible && Theme.animations
                from: 0; to: 360; duration: 1000; loops: Animation.Infinite
            }
        }
    }
}
