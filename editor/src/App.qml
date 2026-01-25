import QtQuick
import QtQuick.Controls
import Phantom 1.0

Rectangle {
    width: 800
    height: 600
    color: "lightgray"

    // 背景に SDL_GPU の描画
    SdlGpuRenderer {
        id: renderer
        anchors.fill: parent
        viewId: 0
    }

    // その上にボタン
    Button {
        text: "Click me!"
        anchors.centerIn: parent
    }
}
