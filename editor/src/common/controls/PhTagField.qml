import QtQuick

// The tag of a node, or the tag something looks for: chosen from those the
// scene has, as one that is a letter off finds nothing and says nothing. A new
// one is typed in place, and only Enter takes it: a field that is merely left
// must not write its tag over those of the other selected nodes.
Item {
    id: root

    property string value: ""
    // The selected objects have different ones.
    property bool mixed: false
    // function() -> [{tag, count}]: those the nodes of the scene have.
    property var sceneTags: () => []
    // What no tag means, where it means something; without it only the icon.
    property string emptyText: ""
    // Says so when no node has the tag: for what looks for one.
    property bool warnsUnknown: false
    // Offers to select the nodes that have it.
    property bool canSelect: false
    // Drawn as the fields of a property row are, rather than as a chip.
    property bool isRow: false
    // What the tag is of. Another: whatever was being typed was not for it.
    property var syncKey: null
    property var revisionKey: null

    readonly property bool typing: typed.active
    readonly property bool isUnknown: {
        revisionKey // asked again when the scene may have changed
        return warnsUnknown && !mixed && value !== ""
                && !sceneTags().some(each => each.tag === value)
    }

    // What tags were given a colour, and the colours: {tag: color}.
    readonly property var colors: editor.tagColors?.all ?? {}

    signal commit(string value)
    signal selectTagged(string value)

    onSyncKeyChanged: typed.active = false

    function pick(tag) {
        if (mixed || tag !== value)
            commit(tag)
    }

    // Its colour, or `none`. Asked by type: the name of a tag may be one that
    // every object of the language answers to ("constructor").
    function colorOf(tag, none) {
        var color = colors[tag]
        return typeof color === "string" ? color : none
    }

    function open() {
        var rows = [], actions = []
        function add(row, action) { rows.push(row); actions.push(action) }
        function addSeparator() { add({ isSeparator: true }, null) }
        var tags = sceneTags()
        tags.forEach(each => add({ text: each.tag, detail: String(each.count),
                                   icon: colorOf(each.tag, "") !== "" ? "tag" : "",
                                   iconColor: colorOf(each.tag, ""),
                                   isCurrent: !mixed && each.tag === value },
                                 () => root.pick(each.tag)))
        if (tags.length > 0)
            addSeparator()
        add({ text: qsTr("New Tag…") }, () => typed.active = true)
        if (mixed || value !== "")
            add({ text: emptyText !== "" ? emptyText : qsTr("Clear Tag") },
                () => root.pick(""))
        var tag = value
        if (!mixed && tag !== "" && editor.tagColors) {
            addSeparator()
            var choices = editor.tagColors.choices(tag)
            add({ text: qsTr("Color"),
                  rows: choices.map(each => ({
                      text: each.label, isCurrent: each.isCurrent,
                      icon: each.color !== "" ? "circle.filled" : "",
                      iconColor: each.color })) },
                chosen => editor.tagColors.set(tag, choices[chosen].name))
        }
        if (canSelect && !mixed && tag !== "") {
            addSeparator()
            add({ text: qsTr("Select All with This Tag") },
                () => root.selectTagged(tag))
        }
        editor.showRowMenu(rows, (index, own) => {
            if (index >= 0)
                actions[index](own)
        }, chip)
    }

    implicitWidth: typing ? 120 : chip.implicitWidth
    implicitHeight: 24

    PhChip {
        id: chip
        objectName: "tagChip"
        anchors { left: parent.left; right: parent.right
                  verticalCenter: parent.verticalCenter }
        height: root.isRow ? parent.height : implicitHeight
        radius: root.isRow ? theme.metric.radiusSmall : height / 2
        sidePadding: root.isRow ? 5 : 7
        endPadding: root.isRow ? 20 : sidePadding
        visible: !root.typing
        iconName: "tag"
        text: root.mixed ? "—" : root.value !== "" ? root.value : root.emptyText
        textColor: !enabled ? theme.color.textDisabled
                 : root.isUnknown ? theme.color.warning
                 : root.value !== "" && !root.mixed ? theme.color.text
                 : theme.color.textMuted
        // A tag nobody has says so first.
        iconColor: !enabled || root.mixed || root.isUnknown
                   ? textColor : root.colorOf(root.value, textColor)
        onClicked: root.open()

        PhIcon {
            anchors { right: parent.right; rightMargin: 5
                      verticalCenter: parent.verticalCenter }
            visible: root.isRow
            name: "chevron-down"
            color: theme.color.textMuted
            size: 10
        }
        PhToolTip {
            textFormat: Text.PlainText
            text: root.mixed ? qsTr("The selected objects have different tags")
                : root.isUnknown ? qsTr("No node of the scene has the tag \"%1\"").arg(root.value)
                : root.isRow ? (chip.truncated ? root.value : "")
                : root.value !== "" ? qsTr("Tag: %1").arg(root.value)
                : qsTr("Add a tag, for scripts and Nearby to find the node by")
        }
    }

    Loader {
        id: typed
        anchors.fill: parent
        active: false
        sourceComponent: PhTextField {
            objectName: "newTag"
            placeholderText: qsTr("New tag")
            font.pixelSize: theme.font.size.normal
            leftPadding: 6
            background: Rectangle { color: theme.color.field.backgroundFlat
                                    radius: theme.metric.radiusSmall }
            Component.onCompleted: forceActiveFocus()
            onActiveFocusChanged: if (!activeFocus) typed.active = false
            Keys.onEscapePressed: typed.active = false
            onAccepted: {
                var tag = text.trim()
                typed.active = false
                if (tag !== "")
                    root.pick(tag)
            }
        }
    }
}
