import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import PhantomEditor

// Font search form (see PhObjectField): the fonts of the project, and those of
// this computer, each beside a few of its letters. Context props: `candidates`
// ([{id, name}]) of the project, `currentId`. Result: { id } of one of the
// project ("" = None), or { family, style } of one of the computer.
Item {
    id: form
    implicitWidth: 460
    implicitHeight: 520

    // What a font is shown with, as far as it has the letters.
    readonly property string latin: "AaBb 123"
    readonly property string japanese: "あア亜 "

    readonly property var system: editor.systemFonts()
    readonly property var project: candidates.map(font => {
        const named = editor.systemFontOf(font.id)
        const there = named.family !== undefined
                      ? form.system.find(each => each.family === named.family) : undefined
        return { section: qsTr("In This Project"), id: font.id, name: font.name,
                 local: "", family: there ? there.family : "", style: named.style || (there ? there.style : ""),
                 styles: there ? there.styles : [], hasJapanese: there ? there.hasJapanese : false }
    })
    readonly property var installed: system.map(font => ({
        section: qsTr("On This Computer"), id: "", name: font.family, local: font.local,
        family: font.family, style: font.style, styles: font.styles, hasJapanese: font.hasJapanese }))

    // A picture of one Qt does not know by a name, a file of the project or a
    // font set; none for any other, and a Text shows it.
    component Sample: Image {
        property var font: null
        property int size: 16
        property real most: parent.width
        property bool isAtRight: false
        readonly property real ratio: Screen.devicePixelRatio
        // `at` in the parent, or as near as a pixel of the screen begins:
        // between two of them it would be blurred. The parents are gone through
        // here, as mapToItem would not say when one of them moves.
        function onPixel(at, axis) {
            let from = 0
            for (let item = parent; item; item = item.parent) from += item[axis]
            return Math.round((from + at) * ratio) / ratio - from
        }
        source: font !== null && font.id !== "" && font.family === ""
            ? editor.fontSample(font.id, form.japanese + form.latin, Math.round(size * ratio), theme.color.text)
            : ""
        width: Math.min(implicitWidth / ratio, most)
        height: Math.min(implicitHeight / ratio, parent.height)
        x: onPixel(isAtRight ? parent.width - width : 0, "x")
        y: onPixel((parent.height - height) / 2, "y")
        fillMode: Image.PreserveAspectFit
        horizontalAlignment: isAtRight ? Image.AlignRight : Image.AlignLeft
    }

    // Full-width letters are the same as others: "ＭＳ ゴシック".
    function plain(text) { return text.normalize("NFKC").toLowerCase() }
    readonly property var entries: {
        const sought = plain(searchField.text.trim())
        const fits = font => sought === "" || plain(font.name).includes(sought)
                             || plain(font.local).includes(sought)
        const none = { section: "", id: "", name: qsTr("None"), local: "", family: "", style: "",
                       styles: [], hasJapanese: false }
        return (sought === "" ? [none] : []).concat(project.filter(fits), installed.filter(fits))
    }
    readonly property var chosen: entries[list.currentIndex] ?? null
    // Of the chosen one, where it has several.
    property string style: ""
    onChosenChanged: style = chosen ? chosen.style : ""

    property var result: !chosen ? ({})
        : chosen.family !== "" && (chosen.id === "" || style !== chosen.style)
          ? ({ family: chosen.family, style: style }) : ({ id: chosen.id })

    ColumnLayout {
        anchors.fill: parent; anchors.margins: 12
        spacing: 8

        PhTextField {
            id: searchField
            objectName: "search"
            Layout.fillWidth: true
            placeholderText: qsTr("Search...")
            onAccepted: if (form.chosen) dialog.accept()
            Component.onCompleted: forceActiveFocus()
            Keys.onDownPressed: list.incrementCurrentIndex()
            Keys.onUpPressed: list.decrementCurrentIndex()
        }
        ListView {
            id: list
            objectName: "fonts"
            Layout.fillWidth: true; Layout.fillHeight: true
            clip: true; model: form.entries
            boundsBehavior: Flickable.StopAtBounds
            ScrollBar.vertical: PhScrollBar {}
            onModelChanged: {
                const at = currentId === "" ? 0 : form.entries.findIndex(font => font.id === currentId)
                currentIndex = form.entries.length === 0 ? -1 : Math.max(at, 0)
                positionViewAtIndex(currentIndex, ListView.Center)
            }
            delegate: Column {
                id: row
                required property var modelData
                required property int index
                readonly property bool isFirst: modelData.section !== ""
                    && (index === 0 || form.entries[index - 1].section !== modelData.section)
                width: list.width
                Text {
                    visible: row.isFirst
                    height: 24
                    leftPadding: 6
                    verticalAlignment: Text.AlignVCenter
                    text: row.modelData.section
                    color: theme.color.textMuted
                    font.pixelSize: theme.font.size.small
                }
                Rectangle {
                    width: parent.width; height: 28; radius: 2
                    color: list.currentIndex === row.index ? theme.color.selectionSoft
                         : rowArea.containsMouse ? theme.color.rowHover : "transparent"
                    Row {
                        anchors { left: parent.left; right: sample.left
                                  verticalCenter: parent.verticalCenter; leftMargin: 6; rightMargin: 8 }
                        spacing: 8
                        clip: true
                        Text {
                            text: row.modelData.local || row.modelData.name
                            color: row.modelData.family === "" && row.modelData.id === ""
                                   ? theme.color.textSubtle : theme.color.text
                            font.pixelSize: theme.font.size.normal
                        }
                        Text {
                            visible: row.modelData.local !== ""
                            text: row.modelData.name
                            color: theme.color.textMuted
                            font.pixelSize: theme.font.size.normal
                        }
                    }
                    Item {
                        id: sample
                        readonly property real most: parent.width * 0.45
                        anchors { right: parent.right; top: parent.top; bottom: parent.bottom; rightMargin: 14 }
                        width: words.visible ? words.width : picture.width
                        Sample {
                            id: picture
                            objectName: "sample"
                            font: row.modelData
                            most: sample.most
                            isAtRight: true
                        }
                        Text {
                            id: words
                            anchors { right: parent.right; verticalCenter: parent.verticalCenter }
                            visible: row.modelData.family !== ""
                            width: Math.min(implicitWidth, sample.most)
                            text: !visible ? "" : (row.modelData.hasJapanese ? form.japanese : "") + form.latin
                            textFormat: Text.PlainText
                            color: theme.color.text
                            font.family: visible ? row.modelData.family : theme.font.family
                            font.styleName: visible ? row.modelData.style : ""
                            font.pixelSize: 16
                            renderType: Text.NativeRendering
                            clip: true
                        }
                    }
                    MouseArea {
                        id: rowArea
                        anchors.fill: parent; hoverEnabled: true
                        onClicked: list.currentIndex = row.index
                        onDoubleClicked: { list.currentIndex = row.index; dialog.accept() }
                    }
                }
            }
            Text {
                anchors.centerIn: parent
                visible: form.entries.length === 0
                text: qsTr("No font is called that")
                color: theme.color.textMuted
                font.pixelSize: theme.font.size.normal
            }
        }
        // The chosen one, as heavy as it will be.
        RowLayout {
            Layout.fillWidth: true; Layout.fillHeight: false // the list has the rest
            Layout.preferredHeight: 44
            spacing: 8
            Item {
                Layout.fillWidth: true; Layout.fillHeight: true
                visible: shownPicture.source != ""
                Sample {
                    id: shownPicture
                    objectName: "shown"
                    font: form.chosen
                    size: 26
                }
            }
            Text {
                visible: shownPicture.source == ""
                Layout.fillWidth: true
                readonly property bool isShown: form.chosen !== null && form.chosen.family !== ""
                text: !isShown ? "" : (form.chosen.hasJapanese ? form.japanese : "") + form.latin
                textFormat: Text.PlainText
                color: theme.color.text
                font.family: isShown ? form.chosen.family : theme.font.family
                font.styleName: isShown ? form.style : ""
                font.pixelSize: 26
                renderType: Text.NativeRendering
                elide: Text.ElideRight
            }
            PhComboBox {
                id: styleBox
                objectName: "style"
                Layout.preferredWidth: 150
                visible: form.chosen !== null && form.chosen.styles.length > 0
                model: form.chosen ? form.chosen.styles : []
                // Set, not bound: other styles take it back to the first of them.
                function show() { currentIndex = form.chosen ? form.chosen.styles.indexOf(form.style) : -1 }
                onModelChanged: show()
                Component.onCompleted: show()
                onActivated: index => form.style = form.chosen.styles[index]
                Connections {
                    target: form
                    function onStyleChanged() { styleBox.show() }
                }
            }
        }
    }
}
