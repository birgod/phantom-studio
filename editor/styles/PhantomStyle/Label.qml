import QtQuick
import QtQuick.Templates as T
import Phantom

T.Label {
    color: enabled ? Theme.color.text : Theme.color.textDisabled
    linkColor: Theme.color.info
    font.pixelSize: Theme.font.size.normal
}
