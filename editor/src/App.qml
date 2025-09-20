import QtQuick
import QtQuick.Controls
import Phantom 1.0

Rectangle {
    width: 800
    height: 600
    color: "lightgray"

    // 背景に BGFX の描画
    BgfxRenderer {
        id: renderer
        anchors.fill: parent
    }

    // その上にボタン
    Button {
        text: "Click me!"
        anchors.centerIn: parent
    }
}
