#pragma once

class QWidget;

// Opens the settings window: a native, resizable, non-modal QDialog hosting
// SettingsWindow.qml, in the editor's "Qt Native + QML" shape.
//
// Non-modal and buttonless on purpose. Settings apply as they are edited and
// are written straight to their scope's file, so there is nothing to confirm
// and no reason to block the rest of the editor while they are open.
// Calling it again raises the existing window instead of opening a second one.
void phShowSettingsDialog(QWidget *parent);
