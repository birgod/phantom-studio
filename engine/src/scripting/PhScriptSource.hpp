#pragma once

#include "core/PhRef.hpp"
#include "reflection/PhApi.hpp"
#include "resource/script/PhScriptResource.hpp"

#include <string>

// Which script asset a scripted object runs, and which class in it. Always an
// asset: code written into the object would be a second kind of script to
// write, find, import and build, for what New Script already makes in one step.
struct PH_API PhScriptSource {
  // Named, not used: nothing about a script runs on the resource.
  PhRef<PhScriptResource> asset;
  // Which class in the module to instantiate. Empty means "the only one",
  // which is how a single-class file needs no ceremony.
  std::string className;

  // Module id inside the language's domain: the asset's id, which stays the
  // same across renames. Empty without an asset.
  std::string moduleId() const;

  std::string sourceCode() const;
  const std::string &sourceLanguage() const;
  bool empty() const;
};
