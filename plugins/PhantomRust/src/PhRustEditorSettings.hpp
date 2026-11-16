#pragma once

#include <settings/PhSettings.hpp>

#include <string>

// Where Rust scripting meets the editor.
//
// The plugin owns it rather than the editor: the setting is only meaningful
// while this plugin is loaded, and it appears and disappears with it instead
// of leaving a dead field behind for a language the build cannot run.
//
// Editor domain, because a headless build never opens a language server. User
// scope, because which tools someone has installed is personal -- a teammate on
// another machine has a different path, or none at all.
class PhRustEditorSettings : public PhSettings {
public:
  // Command that starts a Rust language server for the built-in editor.
  //
  // Defaulted, unlike C#'s, because there is only one server and only one
  // spelling of it. What C# has to leave empty is a *choice* -- OmniSharp, a
  // Roslyn server, a path -- and guessing wrong there is worse than staying
  // quiet. Here the name is not in question.
  //
  // It is not necessarily installed, though: rustup puts a `rust-analyzer` shim
  // on PATH whether or not the component behind it exists, so the default can
  // fail with "Unknown binary" until `rustup component add rust-analyzer` has
  // been run. That is a one-line fix the author makes once, and naming the
  // right command is what tells them which one -- an empty default would leave
  // them with no completion and nothing to go on.
  //
  // It resolves the project through the generated Cargo.toml at the project
  // root, which names both the script crate and the generated engine API -- so
  // completion covers a plugin's types the moment the plugin is loaded, with no
  // editor-side configuration at all.
  std::string languageServer = "rust-analyzer";
};
