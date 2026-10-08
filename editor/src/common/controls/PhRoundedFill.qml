import QtQuick

// PhRoundedFill: a Rectangle's colour and radius, drawn as an image.
//
// For what sits under an icon in every row of a list or a tree: a type badge,
// a swatch. A rounded Rectangle there costs the row a draw of its own. The
// scene graph draws what blends in order, and gathers into one batch only what
// is drawn the same way -- so an icon lying on a Rectangle cannot join the
// icons of the rows above it: its own Rectangle comes between them, and is
// drawn another way. A tree of sixteen rows drew its sixteen icons in sixteen
// batches, and on Direct3D 12 each batch is four GPU buffers allocated one at
// a time, some three milliseconds of the panel's first frame apiece.
//
// An image is drawn the way an icon is. Fill and icon then go in one batch
// for all the rows together, as long as they share an opacity.
//
// Not a general Rectangle: no border, no gradient, and a new image for every
// size and colour it is given -- so not for anything that resizes or changes
// colour continuously.
Image {
    id: root

    property color color: "transparent"
    property real radius: 0

    sourceSize: Qt.size(width, height)
    smooth: true
    source: width > 0 && height > 0
            ? "image://phicon/?fill=" + encodeURIComponent(root.color)
              + "&radius=" + root.radius + "&width=" + root.width
            : ""
}
