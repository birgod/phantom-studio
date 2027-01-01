import QtQuick

// An asset named by its path (assets://Show.asset) and not by its id: a field
// like those of other references, chosen from what the object offers
// (PhMeta::OptionsMethod, widget "asset") or dropped from the asset browser.
PhObjectField {
    id: root
    property string value: ""
    // The paths, and what each is called.
    property var options: []
    property var labels: []
    // Optional: function() -> {options, labels}, as they are now.
    property var optionsNow: null
    signal commit(string value)

    readonly property int _index: (options ?? []).indexOf(value)

    isPath: true
    refTypeName: "Asset"
    currentId: value
    choiceIds: options ?? []
    // One that is gone is shown, not lost.
    valueName: value === "" ? "None"
               : _index >= 0 ? ((labels ?? [])[_index] ?? value)
                             : qsTr("%1 (missing)").arg(value)
    candidatesProvider: () => {
        const now = optionsNow ? optionsNow() : { options: options, labels: labels }
        return (now.options ?? []).map((path, i) => ({ id: path, name: now.labels?.[i] ?? path }))
    }
    onCommitId: id => root.commit(id)
}
