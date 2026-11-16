#pragma once

#include "reflection/PhApi.hpp"
#include "reflection/PhVariant.hpp"
#include "scripting/PhScriptSource.hpp"

#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

class PhObject;
class PhScriptInstance;
class PhTypeInfo;

// The script side of an object: it owns the script instance, the class binding
// and the authored values, and forwards lifecycle hooks to the script.
//
// Held by the PhObject it belongs to, not inherited from -- which is what lets
// any object be scripted rather than only the few that were given a host class
// of their own. Created on demand: an object that never gets a script never
// pays for one.
class PH_API PhScriptHost {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  explicit PhScriptHost(PhObject &owner);
  virtual ~PhScriptHost();

  PhScriptHost(const PhScriptHost &) = delete;
  PhScriptHost &operator=(const PhScriptHost &) = delete;

  const PhScriptSource &scriptSource() const;
  void setScriptSource(PhScriptSource source);

  // The source's fields, so every host publishes the same five properties
  // without repeating the storage. Changing one leaves the instance alone:
  // attachScript decides when to rebuild.
  PhRef<PhScriptResource> scriptAsset() const;
  void setScriptAsset(PhRef<PhScriptResource> asset);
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

  // A host that was told to run a script and has no class to run.
  //
  // The script may not compile, or its asset may have been deleted out from
  // under it. Either way the object stays where it is, keeping the reference
  // and the values authored against it, so the damage is visible and undoing it
  // is a matter of fixing the script rather than rebuilding the scene. Unity
  // calls this a missing script.
  bool scriptMissing() const;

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

  // The class named is about to stop existing: every host bound to it drops its
  // instance and its type pointer, and says why.
  //
  // Not optional -- a host reports the script's PhTypeInfo as its own, and that
  // object is freed when the class is unregistered, so a host left holding it
  // would hand out freed memory the next time anything asked what it is.
  // Nothing else is touched: the reference and the authored values are the
  // object's, not the class's, and a class that comes back rebinds to them.
  static size_t forgetClass(std::string_view className,
                            const std::string &diagnostic);

  // The script asset named is gone: every host referencing it lets go of it and
  // says why, keeping the class name so the object can still name what it lost.
  //
  // Dropping the reference is the point. The resource object outlives the file
  // -- whoever holds it keeps it alive -- so a host that kept pointing at it
  // would go on finding the deleted script's text and quietly redefine the
  // class from it the next time anything asked.
  static size_t forgetAsset(const std::string &assetId,
                            const std::string &diagnostic);

protected:
  // Forward a lifecycle hook. Absent methods are not an error.
  PhVariant callScript(std::string_view method,
                       std::span<const PhVariant> args = {});

private:
  // The object this host belongs to, given at construction rather than
  // recovered by a cast: a host is something an object *has*, and any PhObject
  // may have one, so there is no base class to cast back to.
  PhObject *_owner = nullptr;

protected:
  PhObject *scriptOwner() { return _owner; }
};

// Recover the host from an object pointer handed around by the reflection
// layer. Null for anything that is not scripted.
PH_API PhScriptHost *phScriptHostOf(void *object);
