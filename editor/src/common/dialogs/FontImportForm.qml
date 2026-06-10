import QtQuick
import QtQuick.Controls
import "../controls"
import QtQuick.Layouts

// System font picker. Context object: `assetModel` (provides family/style lists).
Item {
    id: form
    implicitWidth: 380
    implicitHeight: col.implicitHeight + 24

    property var result: ({
        family: familyCombo.currentText,
        style: styleCombo.currentText,
        copy: copyRadio.checked
    })

    ColumnLayout {
        id: col
        anchors { left: parent.left; right: parent.right; top: parent.top; margins: 12 }
        spacing: 8

        Label { text: "Family" }
        ComboBox {
            id: familyCombo
            Layout.fillWidth: true
            editable: true
            model: assetModel.systemFontFamilies()
            onCurrentTextChanged: styleCombo.model = assetModel.systemFontStyles(currentText)
            Component.onCompleted: if (count > 0) currentIndex = 0
        }

        Label { text: "Style" }
        ComboBox { id: styleCombo; Layout.fillWidth: true }

        RowLayout {
            spacing: 12
            PhRadioButton { id: copyRadio; text: "Copy into project"; checked: true }
            PhRadioButton { text: "Reference" }
        }
    }
}
