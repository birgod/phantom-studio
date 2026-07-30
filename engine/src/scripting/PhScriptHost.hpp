#pragma once

#include "PhApi.hpp"
#include "PhScriptSource.hpp"
#include "PhVariant.hpp"
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

class PhObject;
class PhScriptInstance;
class PhTypeInfo;

// The native side of a scripted object: it owns the script instance, reports
// the script's type as its own, and forwards lifecycle calls.
//
// Hosts derive from it alongside their engine base
// (`class PhScriptComponent3d : public PhComponent3d, public PhScriptHost`),
// and must list the engine base FIRST: the reflection layer passes objects
// around as void*, and the dynamic type's accessors recover the object through
// its PhObject subobject.
class PH_API PhScriptHost {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhScriptHost();
  virtual ~PhScriptHost();

  PhScriptHost(const PhScriptHost &) = delete;
  PhScriptHost &operator=(const PhScriptHost &) = delete;

  const PhScriptSource &scriptSource() const;
  void setScriptSource(PhScriptSource source);

  // The source's fields, so every host publishes the same five properties
  // without repeating the storage. Changing one leaves the instance alone:
  // attachScript decides when to rebuild.
  PhSharedRef<PhScriptResource> scriptAsset() const;
  void setScriptAsset(PhSharedRef<PhScriptResource> asset);
  PhScriptSourceMode scriptMode() const;
  void setScriptMode(PhScriptSourceMode mode);
  const std::string &scriptCode() const;
  void setScriptCode(const std::string &code);
  const std::string &scriptLanguage() const;
  void setScriptLanguage(const std::string &language);
  const std::string &scriptClass() const;
  void setScriptClass(const std::string &className);

  // Null until a class is attached.
  PhScriptInstance *scriptInstance() const;
  PhTypeInfo *scriptType() const;
  const std::string &scriptClassName() const;
  const std::string &scriptDiagnostic() const;

  // Bind the class without building an instance.
  //
  // Editing a scene needs the class -- its name, its exported properties, its
  // type for serialization -- but not a running object. Building one would
  // execute the script, and a script only runs when the user asks or the scene
  // does, so this is what a loaded-but-not-playing object gets.
  bool resolveScriptClass();

  // Build the instance described by the current source. Safe to call again:
  // it detaches first. False (with a diagnostic) when the class is unknown or
  // construction failed -- the host stays alive and unscripted, so a broken
  // script never removes an object from the scene.
  //
  // This is where the script first runs, so callers hold it until they mean it.
  bool attachScript();

  // Drop the instance, keeping the class binding and the authored values. What
  // stopping a scene does: the object goes back to being editable.
  void releaseScriptInstance();

  // Drop everything, class binding included.
  void detachScript();

  // --- Authored values ----------------------------------------------------
  //
  // The exported properties as the user set them, held here rather than in the
  // instance because for most of an object's life there is no instance: this is
  // what the property panel edits and what serialization writes. An instance,
  // once built, is seeded from these.
  const PhVariant *scriptValue(std::string_view name) const;
  void setScriptValue(std::string_view name, const PhVariant &value);

  // Swap in a freshly built instance, carrying exported state across. This is
  // the hot-reload path; it keeps the host and its place in the scene.
  bool reattachScript();

  // The object this host is part of. Public so a caller can place it -- which
  // scene owns it, and therefore which thread may rebuild it.
  PhObject *scriptOwnerObject() { return scriptOwner(); }

  // Every live host, so a reload can find the objects it has to rebuild.
  // Registration happens in the constructor: a host is discoverable from the
  // moment it exists, whether or not it ever gets a script.
  static std::vector<PhScriptHost *> liveHosts();

protected:
  // Forward a lifecycle hook. Absent methods are not an error.
  PhVariant callScript(std::string_view method,
                       std::span<const PhVariant> args = {});

  // The object this host is a part of. Implemented by the concrete host as
  // `return this;` so the mixin can reach the PhObject side of a class it
  // knows nothing about.
  virtual PhObject *scriptOwner() = 0;
};

// Recover the host from an object pointer handed around by the reflection
// layer. Null for anything that is not scripted.
PH_API PhScriptHost *phScriptHostOf(void *object);
