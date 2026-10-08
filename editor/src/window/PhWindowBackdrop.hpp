#pragma once

// What a window shows before it has drawn anything: the theme's background
// instead of white.
//
// Windows puts a window on screen the instant it is shown, and a window whose
// first frame is a while coming -- anything holding a QQuickWidget, which sets
// up its scene graph and draws before the window can present -- sits there
// unpainted until then: a white rectangle, for a fifth of a second in the
// main window's case. In the background's colour it reads as the window
// arriving empty rather than as a flash.
//
// Every window of the editor's, once installed: the main window, the dialogs,
// a panel floated off. Follows the theme. Windows only; elsewhere this does
// nothing.
void phInstallWindowBackdrop();
