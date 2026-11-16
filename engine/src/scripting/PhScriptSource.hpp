#pragma once

#include "reflection/PhApi.hpp"
#include "resource/PhResourceClaim.hpp"
#include "resource/script/PhScriptResource.hpp"

#include <string>

// Where a scripted object's code lives, and which class in it to run.
//
//   Asset    - a script asset, shared by every object that references it.
//   Embedded - the code is stored in the scene/prefab itself. Godot's built-in
//              script: the convenience of writing something small in place,
//              without a second execution model.
enum class PhScriptSourceMode { Asset, Embedded };

struct PH_API PhScriptSource {
  PhScriptSourceMode mode = PhScriptSourceMode::Asset;
  PhResourceClaim<PhScriptResource> asset;
  // Embedded only.
  std::string code;
  std::string language;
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

  // Module id inside the language's domain. Asset-backed scripts get theirs
  // from the asset path so imports between assets line up with the file tree;
  // embedded ones get one derived from the owning object's id.
  std::string moduleId(const std::string &ownerId) const;

  // The asset as a reference, for reflection: registered through these (not a
  // lambda) so the property is typed as one and carries RefType -- otherwise
  // it was saved as nothing and could not be set by id from MCP or a script.
  PhRef<PhScriptResource> getAsset() const;
  void setAsset(PhRef<PhScriptResource> resource);

  const std::string &sourceCode() const;
  const std::string &sourceLanguage() const;
  bool empty() const;
};
