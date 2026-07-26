import QtQuick
import QtQuick.Templates as T
import Phantom

// QML menus are the exception in this editor (menus are normally native
// QMenu), so this covers the few in-scene popups.
T.Menu {
    id: control

    implicitWidth: Math.max(implicitBackgroundWidth + leftInset + rightInset,
                            contentWidth + leftPadding + rightPadding)
    implicitHeight: Math.max(implicitBackgroundHeight + topInset + bottomInset,
                             contentHeight + topPadding + bottomPadding)
    margins: 0
    overlap: 1
    padding: Theme.metric.spacingSmall

    delegate: MenuItem {}

    contentItem: ListView {
        implicitHeight: contentHeight
        model: control.contentModel
        interactive: Window.window
                     ? contentHeight + control.topPadding + control.bottomPadding
                       > control.height : false
        clip: true
        currentIndex: control.currentIndex
        T.ScrollIndicator.vertical: ScrollIndicator {}
    }

    background: Rectangle {
        implicitWidth: 160
        color: Theme.color.overlay
        border.color: Theme.color.border
        radius: Theme.metric.radius
    }
}
