import QtQuick
import QtQuick.Templates as T
import Phantom

T.ComboBox {
    id: control

    implicitWidth: Math.max(implicitBackgroundWidth + leftInset + rightInset,
                            implicitContentWidth + leftPadding + rightPadding)
    implicitHeight: Math.max(implicitBackgroundHeight + topInset + bottomInset,
                             implicitContentHeight + topPadding + bottomPadding,
                             implicitIndicatorHeight + topPadding + bottomPadding)
    leftPadding: Theme.metric.spacing
    rightPadding: Theme.metric.spacingHuge + Theme.metric.spacing
    font.pixelSize: Theme.font.size.small

    delegate: ItemDelegate {
        required property var model
        required property int index
        width: ListView.view.width
        text: model[control.textRole] !== undefined ? model[control.textRole]
                                                    : String(model)
        font.pixelSize: Theme.font.size.small
        highlighted: control.highlightedIndex === index
        hoverEnabled: control.hoverEnabled
    }

    // Chevron drawn from two strokes: no icon dependency in the style.
    indicator: Item {
        x: control.mirrored ? control.padding
                            : control.width - width - control.padding
        y: control.topPadding + (control.availableHeight - height) / 2
        width: 10
        height: 10
        opacity: control.enabled ? 1 : 0.5
        Rectangle {
            x: 0; y: 4; width: 6; height: 1.5; radius: 0.75
            color: Theme.color.textMuted
            transformOrigin: Item.Left; rotation: 45
        }
        Rectangle {
            x: 10; y: 4; width: 6; height: 1.5; radius: 0.75
            color: Theme.color.textMuted
            transformOrigin: Item.Right; rotation: -45
        }
    }

    contentItem: T.TextField {
        leftPadding: 0
        rightPadding: 0
        text: control.editable ? control.editText : control.displayText
        enabled: control.editable
        autoScroll: control.editable
        readOnly: control.down
        inputMethodHints: control.inputMethodHints
        validator: control.validator
        selectByMouse: control.selectTextByMouse
        font: control.font
        color: control.enabled ? Theme.color.control.text
                               : Theme.color.control.textDisabled
        selectionColor: Theme.color.selection
        selectedTextColor: Theme.color.selectionText
        verticalAlignment: Text.AlignVCenter
    }

    background: Rectangle {
        implicitWidth: 100
        implicitHeight: Theme.metric.controlHeight
        radius: Theme.metric.radiusSmall
        color: !control.enabled ? Theme.color.surfaceAlt
             : control.down ? Theme.color.control.pressed
             : control.hovered ? Theme.color.control.hover
             : Theme.color.control.background
        border.color: control.visualFocus ? Theme.color.focusRing
                                          : Theme.color.control.border
        border.width: control.editable ? 1 : 0
    }

    popup: T.Popup {
        y: control.height
        width: control.width
        height: Math.min(contentItem.implicitHeight, control.Window.height - topMargin - bottomMargin)
        topMargin: Theme.metric.spacing
        bottomMargin: Theme.metric.spacing
        padding: 1

        contentItem: ListView {
            clip: true
            implicitHeight: contentHeight
            model: control.delegateModel
            currentIndex: control.highlightedIndex
            highlightMoveDuration: 0
            T.ScrollIndicator.vertical: ScrollIndicator {}
        }

        background: Rectangle {
            color: Theme.color.overlay
            border.color: Theme.color.border
            radius: Theme.metric.radius
        }
    }
}
