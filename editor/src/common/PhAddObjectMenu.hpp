#pragma once

#include "common/PhEditorApi.hpp"
#include <scene/PhObjectPreset.hpp>

#include <QString>
#include <functional>

class QMenu;

// The "Add Object" entries for a 3D or 2D scene, wherever they are offered (the
// outliner's menu, a viewport's): Empty Node, then every preset
// (PhObjectPresetRegistry) in a submenu of its category. `add` is called with
// the chosen preset's id, or an empty one for the empty node.
PH_EDITOR_API void
phFillAddObjectMenu(QMenu *menu, PhSceneKind kind,
                    std::function<void(const QString &presetId)> add);
