#pragma once

#include "reflection/PhMetaKey.hpp"

// Metadata of a PhSettings section.
namespace PhMeta {
// Type-level, on a PhSettings section. The two are independent: where a
// section is stored (who owns it) and who honours it (engine or editor).
// "Project" | "User" -- committed with the project, or personal to this user.
inline constexpr PhMetaKey<std::string> SettingsScope{"settingsScope"};
// "Runtime" | "Editor" -- honoured by the headless engine, or by the GUI only.
inline constexpr PhMetaKey<std::string> SettingsDomain{"settingsDomain"};
// Type-level. What the settings window calls the section, where the name of its
// type says too little on its page (ResourceSettings: "Memory"). The page is
// PhMeta::Category.
inline constexpr PhMetaKey<std::string> SettingsTitle{"settingsTitle"};
// Type-level. Names a QML file that replaces the generated property grid for
// this section. For the sections a grid cannot express -- a list of plugins
// with versions and states, a server's live status, a palette of swatches.
// Sections without it are rendered from reflection as usual.
inline constexpr PhMetaKey<std::string> SettingsPage{"settingsPage"};
} // namespace PhMeta
