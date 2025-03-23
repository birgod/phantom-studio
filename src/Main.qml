import QtQuick 2.15
import QtQuick.Window 2.15
import Phantom 1.0

Window {
    id: window
    width: 800
    height: 600
    visible: true
    title: "bgfx + Qt6.9 Linux OpenGL"
    color: "#2c2c2c"

    BgfxRenderer {
        width: 800
        height: 600
    }
}
