#pragma once

#include "reflection/PhApi.hpp"
#include "resource/PhResourceClaim.hpp"
#include "resource/script/PhScriptResource.hpp"

#include <string>

// Which script asset a scripted object runs, and which class in it. Always an
// asset: code written into the object would be a second kind of script to
// write, find, import and build, for what New Script already makes in one step.
struct PH_API PhScriptSource {
  PhResourceClaim<PhScriptResource> asset;
  // Which class in the module to instantiate. Empty means "the only one",
  // which is how a single-class file needs no ceremony.
  std::string className;

  PhScriptSource() = default;
  PhScriptSource(PhScriptSource &&) = default;
  PhScriptSource &operator=(PhScriptSource &&) = default;

  // Copyable, which the reference inside is not: a PhResourceClaim holds an
  // active claim on the resource that has to be released exactly once, so it
  // cannot be copied without deciding whether the copy claims it too. It does
  // not -- a copy points at the same script and claims nothing, which is what
  // reading this value out of an object and handing it around means.
  PhScriptSource(const PhScriptSource &other);
  PhScriptSource &operator=(const PhScriptSource &other);

  // Module id inside the language's domain: the asset's id, which stays the
  // same across renames. Empty without an asset.
  std::string moduleId() const;

  // The asset as a reference, for reflection: registered through these (not a
  // lambda) so the property is typed as one and carries RefType -- otherwise
  // it was saved as nothing and could not be set by id from MCP or a script.
  PhRef<PhScriptResource> getAsset() const;
  void setAsset(PhRef<PhScriptResource> resource);

  std::string sourceCode() const;
  const std::string &sourceLanguage() const;
  bool empty() const;
};
