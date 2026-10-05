import QtQuick
import QtQuick.Layouts
import Phantom 1.0
import "../common/controls"

// Unity-style preview footer for PropertiesPanel: collapsible, shown only for
// previewable selections. The viewer component is resolved per previewKind so
// richer per-type viewers (3D orbit, media playback) can slot in later.
Rectangle {
    id: root
    color: theme.color.surface
    visible: propertyModel.previewKind !== ""
    readonly property bool expanded: propertyModel.previewExpanded
    implicitHeight: visible ? headerRow.height + (expanded ? body.height : 0) + 1 : 0
    height: implicitHeight
    clip: true

    function viewerFor(kind) {
        // Anything framed by a 3D camera orbits: a container file and a single
        // mesh inside one are the same viewer, seen from a different session.
        if (kind === "scene3d" || kind === "mesh")
            return orbitViewer
        if (kind === "video")
            return videoViewer
        if (kind === "audio")
            return audioViewer
        if (kind === "material" || kind === "texture" || kind === "media")
            return liveViewer
        return imageViewer
    }

    Rectangle {
        anchors { left: parent.left; right: parent.right; top: parent.top }
        height: 1; color: theme.color.separator
    }

    Item {
        id: headerRow
        anchors { left: parent.left; right: parent.right; top: parent.top; topMargin: 1 }
        height: 24

        RowLayout {
            anchors.fill: parent
            anchors.leftMargin: 8; anchors.rightMargin: 8
            spacing: 6
            Image {
                source: "image://phicon/" + (root.expanded ? "chevron-down" : "chevron-right") + "?color=%23888888"
                sourceSize: Qt.size(12, 12)
            }
            Text { text: "Preview"; color: theme.color.text; font.pixelSize: theme.font.size.normal }
            Item { Layout.fillWidth: true }
            Text {
                text: propertyModel.previewInfo
                color: theme.color.textFaint; font.pixelSize: theme.font.size.small
                elide: Text.ElideMiddle
                Layout.maximumWidth: headerRow.width * 0.6
            }
        }

        MouseArea {
            anchors.fill: parent
            onClicked: propertyModel.previewExpanded = !propertyModel.previewExpanded
        }
    }

    Rectangle {
        id: body
        anchors { left: parent.left; right: parent.right; top: headerRow.bottom }
        height: 200
        visible: root.expanded
        color: theme.color.background

        Loader {
            anchors.fill: parent
            anchors.margins: 8
            sourceComponent: root.viewerFor(propertyModel.previewKind)
        }
    }

    Component {
        id: imageViewer
        Item {
            Image {
                anchors.fill: parent
                source: propertyModel.previewSource
                fillMode: Image.PreserveAspectFit
                asynchronous: true
                smooth: true
                mipmap: true
            }
            Text {
                anchors.centerIn: parent
                visible: propertyModel.previewSource === ""
                text: "Generating…"
                color: theme.color.textDisabled; font.pixelSize: theme.font.size.normal
            }
        }
    }

    Component {
        id: liveViewer
        Item {
            // A texture is drawn by the engine straight into textures of this
            // panel's own where that can be done, and nothing is read back;
            // until its first picture arrives, and wherever it cannot, the
            // pixels below are what is shown.
            PhLiveTexture {
                id: liveTexture
                anchors.fill: parent
                feed: propertyModel.previewKind === "texture" ? propertyModel.previewTextureFeed : null
            }
            PhLiveImage {
                anchors.fill: parent
                visible: !liveTexture.sharing
                source: propertyModel.previewSource
            }
            Text {
                anchors.centerIn: parent
                visible: propertyModel.previewSource === "" && !liveTexture.sharing
                text: (propertyModel.previewKind === "texture" || propertyModel.previewKind === "media")
                      ? "No frames yet"
                      : "Generating…"
                color: theme.color.textDisabled; font.pixelSize: theme.font.size.normal
            }
        }
    }

    Component {
        id: orbitViewer
        Item {
            PhLiveImage {
                anchors.fill: parent
                source: propertyModel.previewSource
            }
            Text {
                anchors.centerIn: parent
                visible: propertyModel.previewSource === ""
                text: "Generating…"
                color: theme.color.textDisabled; font.pixelSize: theme.font.size.normal
            }
            MouseArea {
                anchors.fill: parent
                cursorShape: pressed ? Qt.ClosedHandCursor : Qt.OpenHandCursor
                property real lastX: 0
                property real lastY: 0
                onPressed: (m) => { lastX = m.x; lastY = m.y }
                onPositionChanged: (m) => {
                    propertyModel.orbitPreview(m.x - lastX, m.y - lastY)
                    lastX = m.x
                    lastY = m.y
                }
            }
        }
    }

    Component {
        id: videoViewer
        Item {
            PhLiveImage {
                anchors { left: parent.left; right: parent.right; top: parent.top
                          bottom: transport.top; bottomMargin: 4 }
                source: propertyModel.previewSource
            }
            PhMediaTransport {
                id: transport
                anchors { left: parent.left; right: parent.right; bottom: parent.bottom }
                seekable: true
                playing: propertyModel.videoPreviewPlaying
                position: propertyModel.previewPosition
                duration: propertyModel.previewDuration
                onPlayPause: propertyModel.setVideoPreviewPlaying(!propertyModel.videoPreviewPlaying)
                onStop: propertyModel.stopVideoPreview()
                onSeek: (s) => propertyModel.seekVideoPreview(s)
            }
        }
    }

    Component {
        id: audioViewer
        Item {
            Image {
                anchors { left: parent.left; right: parent.right; top: parent.top
                          bottom: audioTransport.top; bottomMargin: 4 }
                source: propertyModel.previewSource
                fillMode: Image.PreserveAspectFit
                asynchronous: true
                smooth: true
            }
            PhMediaTransport {
                id: audioTransport
                anchors { left: parent.left; right: parent.right; bottom: parent.bottom }
                seekable: true
                playing: propertyModel.audioPreviewPlaying
                position: propertyModel.previewPosition
                duration: propertyModel.previewDuration
                onPlayPause: propertyModel.setAudioPreviewPlaying(!propertyModel.audioPreviewPlaying)
                onStop: propertyModel.stopAudioPreview()
                onSeek: (s) => propertyModel.seekAudioPreview(s)
            }
        }
    }
}
