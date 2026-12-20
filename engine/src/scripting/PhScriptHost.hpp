#pragma once

#include "core/PhObjectScript.hpp"
#include "reflection/PhApi.hpp"
#include "reflection/PhVariant.hpp"
#include "scripting/PhScriptSource.hpp"

#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

class PhScriptInstance;

// The script side of an object: it owns the script instance, the class binding
// and the authored values, and forwards lifecycle hooks to the script.
//
// Held by the PhObject it belongs to, which is what lets any object be
// scripted, and made on demand: one that never gets a script never pays for it.
class PH_API PhScriptHost : public PhObjectScript {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  explicit PhScriptHost(PhObject &owner);
  ~PhScriptHost() override;

  // The object's host: null when it never had a script, or made for one that
  // is about to.
  static PhScriptHost *find(const PhObject &object);
  static PhScriptHost &ensure(PhObject &object);

  PhScriptHost(const PhScriptHost &) = delete;
  PhScriptHost &operator=(const PhScriptHost &) = delete;

  const PhScriptSource &scriptSource() const;
  void setScriptSource(PhScriptSource source);

  // The source's fields. Changing one leaves the instance alone: attachScript
  // decides when to rebuild.
  PhRef<PhScriptResource> scriptAsset() const;
  void setScriptAsset(PhRef<PhScriptResource> asset);
  const std::string &scriptClass() const;
  void setScriptClass(const std::string &className);

  // Null until a class is attached.
  PhScriptInstance *scriptInstance() const;
  PhTypeInfo *type() const override;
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

  // Binds the class, or runs it, when there is a source to take one from.
  void load() override;
  void start() override;
  // Drop the instance, keeping the class binding and the authored values. What
  // stopping a scene does: the object goes back to being editable.
  void stop() override;
  // Drop everything, class binding included.
  void unload() override;
  bool reload() override;
  std::optional<PhVariant> callHook(std::string_view hook,
                                    std::span<const PhVariant> args) override;

  // --- Authored values ----------------------------------------------------
  //
  // The exported properties as the user set them, held here rather than in the
  // instance because for most of an object's life there is no instance: this is
  // what the property panel edits and what serialization writes. An instance,
  // once built, is seeded from these.
  const PhVariant *scriptValue(std::string_view name) const;
  void setScriptValue(std::string_view name, const PhVariant &value);

  // Hands the running instance, if any, what is authored under `name`. A
  // reference is handed as the object it names, and again whenever that
  // object's script is built anew: what the instance holds is the script that
  // is running, whichever of the two started first.
  void giveScriptValue(std::string_view name);

  // What a script on `receiver` is handed in place of `object`: the instance
  // `object`'s own script runs. Null when it runs none, and when the two belong
  // to different threads -- an instance is called straight into, where the
  // object itself is reached through its thread (phRunWhereOwned).
  static PhScriptInstance *instanceFor(const PhObject &receiver,
                                       const PhVariant &object);

  // --- Signals -------------------------------------------------------------
  //
  // Who hears what the script's class declares as a signal
  // (PhScriptClass::signals). Kept here: connections outlast the instance.
  uint64_t connect(const std::string &signal,
                   std::function<void(const PhVariant &)> callback);
  void disconnect(const std::string &signal, uint64_t id);
  // Tells it, on this thread. False, with the log saying why, when the class
  // declares no such signal or `value` is not what it carries.
  bool tell(std::string_view signal, const PhVariant &value);

  // Swap in a freshly built instance, carrying exported state across. This is
  // the hot-reload path; it keeps the host and its place in the scene.
  bool reattachScript();

  // The object this host is part of, for a caller to place it: which scene owns
  // it, and therefore which thread may rebuild it.
  PhObject &owner() const;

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
};
