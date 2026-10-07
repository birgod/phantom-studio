import QtQuick

// Sound device picker. Shows device names and commits the id the audio backend
// gave, which is what survives a restart (a name can change with the system
// language; the id cannot). An empty id is "whatever the system's default is",
// so the first row says which device that is today.
//
// The list is read when the field appears and again each time it is opened: an
// interface is plugged in while the settings window is up more often than not.
PhComboField {
    id: root
    property string value: ""
    property bool capture: false
    property var syncKey: null
    property var forceSyncKey: null
    signal commit(string deviceId)

    textRole: "label"

    function refresh() {
        var devices = editor.listAudioDevices(capture)
        // One interface can be listed by two backends under the same name, so
        // the host API is shown -- but only then. With one backend it says the
        // same thing on every row.
        var hosts = {}
        var hostCount = 0
        for (var h = 0; h < devices.length; ++h)
            if (!(devices[h].host in hosts)) { hosts[devices[h].host] = true; ++hostCount }
        var following = ""
        var entries = []
        var current = value.length === 0 ? 0 : -1
        for (var i = 0; i < devices.length; ++i) {
            var device = devices[i]
            // Every backend marks its own default; the one an empty id opens
            // is the first backend's, which is the first one listed.
            if (device.isDefault && following.length === 0)
                following = device.label
            var parts = []
            if (device.channels > 0) parts.push(qsTr("%1 ch").arg(device.channels))
            if (hostCount > 1 && device.host.length > 0) parts.push(device.host)
            var detail = parts.length > 0 ? "  (" + parts.join(", ") + ")" : ""
            if (device.id === value)
                current = entries.length + 1
            entries.push({ id: device.id, label: device.label + detail })
        }
        entries.unshift({ id: "", label: following.length > 0
                                         ? qsTr("System default  (%1)").arg(following)
                                         : qsTr("System default") })
        // A saved device that is not here right now stays in the list, named
        // for what it is: the sound is going to the default until it returns.
        if (current < 0) {
            current = entries.length
            entries.push({ id: value, label: qsTr("%1  (not attached)").arg(value) })
        }
        model = entries
        currentIndex = current
    }

    Component.onCompleted: refresh()
    onValueChanged: refresh()
    onSyncKeyChanged: refresh()
    onForceSyncKeyChanged: refresh()
    onOpened: refresh()
    onActivated: i => root.commit(model[i].id)
}
