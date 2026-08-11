import QtQuick

// PhTreeView: the editor's name for TreeView, so panels keep one naming
// convention at every call site.
//
// Unlike the rest of the Ph* palette this is not a Qt Quick Controls type
// (TreeView lives in QtQuick) and so has no PhantomStyle counterpart — call
// sites supply their own delegate, which is where the theming happens.
TreeView {
    id: control

    // One actual row height for every editor tree. Supplying it through the
    // view prevents cached delegate implicit heights from being applied only
    // when a hierarchy expansion or collapse triggers a new layout.
    property int itemHeight: 24
    rowHeightProvider: function(_row) { return control.itemHeight }
}
