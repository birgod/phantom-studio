import QtQuick

// The transform gizmo's mode, one button each, the current one lit: the same
// row in every view that has the gizmo (3D, 2D). `view` has an int gizmoMode
// (PhTransformGizmoMode: 0 translate, 1 rotate, 2 scale).
ViewportButtonGroup {
    id: modes
    property var view

    Repeater {
        model: [
            { icon: "arrows-move",      label: qsTr("Move"),   mode: 0 },
            { icon: "rotate-clockwise", label: qsTr("Rotate"), mode: 1 },
            { icon: "arrows-diagonal",  label: qsTr("Scale"),  mode: 2 }
        ]
        delegate: ViewportToolButton {
            required property var modelData
            icon: modelData.icon
            label: modelData.label
            checked: modes.view && modes.view.gizmoMode === modelData.mode
            onTapped: modes.view.gizmoMode = modelData.mode
        }
    }
}
