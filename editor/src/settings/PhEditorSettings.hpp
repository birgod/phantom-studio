#pragma once

#include <settings/PhSettings.hpp>

#include <string>

// How the editor looks and behaves for you.
//
// User scope, not Project: which theme someone likes is not a decision a
// project gets to make for the whole team. Editor domain: a build never reads
// any of it.
class PhEditorSettings : public PhSettings {
public:
  std::string theme = "dark";

  // Newline-separated theme ids, for the property panel's dynamic option list
  // (PhMeta "options_method"). Reflected, so the choices come from the themes
  // actually on disk rather than a list repeated here.
  std::string themeOptions() const;

  void applied() override;
};
