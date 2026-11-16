#pragma once

#include "reflection/PhApi.hpp"

#include <string_view>

// Where a settings section is stored: who owns the value.
enum class PhSettingsScope {
  Project, // <project>/*.toml -- committed, one answer for the whole team
  User,    // <user>/*.toml -- personal, never committed
};

// Who honours a settings section: what the value actually changes.
enum class PhSettingsDomain {
  Runtime, // the engine obeys it, and must do so with no editor present
  Editor,  // only the GUI obeys it; a build never reads it
};

// The two are independent, which is why they are two flags and not one list.
// An editor-only setting can still be a team-wide decision (asset naming), and
// a runtime setting can still be personal (an API token).

// Base of a settings section: one reflected object whose properties are the
// settings themselves. Persistence, defaults, the settings panel and tool
// exposure are all derived from reflection, so a section is declared once,
// next to the code that reads it, and never listed centrally:
//
//   class PhSceneSettings : public PhSettings {
//   public:
//     float fixedTimeStep = 1.0f / 60.0f;
//   };
//
//   PH_REGISTRATION {
//     PhType<PhSceneSettings>("SceneSettings")
//         .module("Scene")
//         .base_class<PhSettings>()
//         .constructor<>()
//         .type_meta(PhMeta::SettingsScope, "Project")
//         .type_meta(PhMeta::SettingsDomain, "Runtime")
//         .property("fixedTimeStep", &PhSceneSettings::fixedTimeStep);
//   }
//
// A section deliberately does not derive from PhObject. It has no identity to
// reference, is not part of any scene, and must stay out of PhObjectRegistry:
// sections can hold credentials, and the generic object tools resolve anything
// that is in that registry.
class PH_API PhSettings {
public:
  virtual ~PhSettings() = default;

  // Called after this section's values changed -- once after a load, and after
  // each edit. Where a value has a live consumer that must be told (rebind a
  // port, reload a theme), tell it here rather than polling.
  virtual void applied() {}
};

// Spelling of the enums as they appear in PhMeta::SettingsScope /
// SettingsDomain. Unknown or absent text falls back to the safest reading:
// personal storage (never committed) and editor-only effect (never changes a
// build).
PH_API PhSettingsScope phParseSettingsScope(std::string_view text);
PH_API PhSettingsDomain phParseSettingsDomain(std::string_view text);
PH_API std::string_view phSettingsScopeName(PhSettingsScope scope);
PH_API std::string_view phSettingsDomainName(PhSettingsDomain domain);
