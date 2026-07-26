import QtQuick
import QtQuick.Templates as T
import Phantom

// Thin overlay scrollbar: invisible track, handle fades in on hover/drag so it
// never competes with panel content.
T.ScrollBar {
    id: control

    implicitWidth: Math.max(implicitBackgroundWidth + leftInset + rightInset,
                            implicitContentWidth + leftPadding + rightPadding)
    implicitHeight: Math.max(implicitBackgroundHeight + topInset + bottomInset,
                             implicitContentHeight + topPadding + bottomPadding)
    padding: 2
    visible: control.policy !== T.ScrollBar.AlwaysOff

    contentItem: Rectangle {
        implicitWidth: control.interactive ? 8 : 4
        implicitHeight: control.interactive ? 8 : 4
        radius: width / 2
        color: control.pressed ? Theme.color.textMuted : Theme.color.borderStrong
        opacity: 0.0

        states: State {
            name: "active"
            when: control.policy === T.ScrollBar.AlwaysOn
                  || (control.active && control.size < 1.0)
            PropertyChanges { control.contentItem.opacity: 0.85 }
        }
        transitions: Transition {
            from: "active"
            SequentialAnimation {
                PauseAnimation { duration: Theme.animations ? 450 : 0 }
                NumberAnimation {
                    target: control.contentItem; property: "opacity"
                    to: 0.0; duration: Theme.animations ? 200 : 0
                }
            }
        }
    }
}
