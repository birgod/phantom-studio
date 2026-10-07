import QtQuick

// Mix picker: which bus a source is heard on, or an output carries. Commits the
// bus's name, which is what the scene stores; an empty name is the master mix,
// so that is the first row.
//
// The list is the project's buses (Settings ▸ Audio ▸ Mix), read when the field
// appears and again each time it is opened.
PhComboField {
    id: root
    property string value: ""
    property var syncKey: null
    property var forceSyncKey: null
    signal commit(string busName)

    textRole: "label"

    function refresh() {
        var names = editor.listAudioBuses()
        var entries = [{ name: "", label: qsTr("Master") }]
        var current = value.length === 0 ? 0 : -1
        for (var i = 0; i < names.length; ++i) {
            if (names[i] === value)
                current = entries.length
            entries.push({ name: names[i], label: names[i] })
        }
        // A name no bus has is heard on the master mix. It stays in the list,
        // said for what it is, rather than the field quietly reading "Master".
        if (current < 0) {
            current = entries.length
            entries.push({ name: value, label: qsTr("%1  (no such bus — master)").arg(value) })
        }
        model = entries
        currentIndex = current
    }

    Component.onCompleted: refresh()
    onValueChanged: refresh()
    onSyncKeyChanged: refresh()
    onForceSyncKeyChanged: refresh()
    onOpened: refresh()
    onActivated: i => root.commit(model[i].name)
}
