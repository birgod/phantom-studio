import QtQuick

// PhTreeView: the editor's name for TreeView, so panels keep one naming
// convention at every call site.
//
// Unlike the rest of the Ph* palette this is not a Qt Quick Controls type
// (TreeView lives in QtQuick) and so has no PhantomStyle counterpart — call
// sites supply their own delegate, which is where the theming happens.
TreeView {}
