import QtQuick

// PhLink: a line of text that opens a page. With no url it is only text.
PhLabel {
    id: link

    property string url: ""
    property color restColor: theme.color.textMuted
    // Marks it as one that leads out of the editor.
    property bool isExternal: false
    signal opened(string url)

    color: hover.hovered && url !== "" ? theme.color.accent : restColor
    elide: Text.ElideRight
    rightPadding: isExternal ? 15 : 0

    Image {
        visible: link.isExternal
        x: link.contentWidth + 4
        anchors.verticalCenter: parent.verticalCenter
        width: 11; height: 11
        sourceSize: Qt.size(22, 22)
        source: "image://phicon/external-link?color="
                + encodeURIComponent(link.color.toString())
    }
    HoverHandler {
        id: hover
        cursorShape: link.url !== "" ? Qt.PointingHandCursor : Qt.ArrowCursor
    }
    TapHandler {
        enabled: link.url !== ""
        onTapped: link.opened(link.url)
    }
}
