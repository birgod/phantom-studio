#pragma once

#include "core/PhRef.hpp"
#include "core/PhSignal.hpp"
#include "reflection/PhApi.hpp"
#include "reflection/PhVariant.hpp"

#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

class PhObject;
class PhScriptHost;
class PhTypeInfo;

struct PH_API PhPropertyChangeEvent {
  PhObject *object = nullptr;
  std::string propertyPath;
  uint64_t revision = 0;
};

class PH_API PhObject {
public:
  using PropertyChangeCallback = PhSignal<PhPropertyChangeEvent>::Callback;
  using PropertyChangeConnectionId =
      PhSignal<PhPropertyChangeEvent>::ConnectionId;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhObject();
  explicit PhObject(std::string id);
  virtual ~PhObject();

  PhObject(PhObject &&) noexcept;
  PhObject &operator=(PhObject &&) noexcept;
  PhObject(const PhObject &) = delete;
  PhObject &operator=(const PhObject &) = delete;

  const std::string &getId() const;
  void setId(std::string id);

  // --- Script ---------------------------------------------------------------
  //
  // Any object can run a script. The host is created the first time one is
  // asked for and holds everything about it -- the source, the class binding,
  // the instance, the authored values -- so an object that is never scripted
  // carries one pointer and nothing else.
  //
  // This is what makes `getTypeInfo()` below able to answer with a type that
  // has no C++ class: the script's.
  PhScriptHost *scriptHost() const;
  PhScriptHost &ensureScriptHost();
  bool hasScript() const;

  // Rebind the script after its source changed.
  //
  // Only the class binding, unless something is already running: pointing an
  // object at a different script must not start executing it. False when there
  // is no script, or when the class is unknown -- scriptDiagnostic says why.
  bool reloadScript();

  // The script class this object is bound to changed: bound, reloaded with a
  // different shape, or dropped. Objects whose own shape comes from the class
  // rebuild it here -- a graph node's ports are declared by the script, and a
  // reload that renames one has to reach the node.
  //
  // Not a script hook: this is the engine telling itself, and no script sees
  // it. Called by PhScriptHost, which is the one place a binding changes.
  virtual void onScriptClassChanged();

  int64_t getRuntimeId() const;

  // The reflected type of this instance. Every reflection-driven path --
  // serialization, the property panel, the AI tools, the bindings -- resolves a
  // type through here, which is what lets an object report a type that has no
  // C++ class behind it: a script class registered at runtime overrides this
  // and the whole stack follows without knowing that scripts exist.
  virtual PhTypeInfo *getTypeInfo() const;

  std::string getTypeName() const;
  bool isA(const std::string &typeName) const;
  std::vector<std::string> getPropertyNames() const;
  std::vector<std::string> getMethodNames() const;
  bool hasProperty(const std::string &name) const;
  bool hasMethod(const std::string &name) const;
  std::string getPropertyTypeName(const std::string &name) const;
  std::string getMethodReturnTypeName(const std::string &name) const;
  std::vector<std::string>
  getMethodParameterNames(const std::string &name) const;
  std::vector<std::string>
  getMethodParameterTypeNames(const std::string &name) const;
  PhVariant getProperty(const std::string &name) const;
  bool setProperty(const std::string &name, const PhVariant &value);
  PhVariant invoke(const std::string &name,
                   const std::vector<PhVariant> &args = {});
  const std::string &getName() const;
  void setName(const std::string &name);

  uint64_t getPropertyRevision() const;
  PropertyChangeConnectionId onPropertyChanged(PropertyChangeCallback callback);
  void disconnectPropertyChanged(PropertyChangeConnectionId id);

  // Whether a PhRef to this object keeps it alive. An asset is shared by
  // whoever uses it and lives as long as one of them does; anything else (a
  // node, a component) belongs to one owner, and a reference only watches it.
  virtual bool isHeldByReferences() const { return false; }
  // One more, or one fewer, of those that hold it in a property is active
  // (PhObjectUses). Only a shared object counts them: a resource is enabled
  // while any one is.
  virtual void beginUse() {}
  virtual void endUse() {}

  // What answers for this object where a `type` is wanted and it is not one:
  // a Graph Scene for its graph. Whoever names an object by id (an assistant,
  // a command's argument) knows the outer one. Null when nothing does.
  virtual PhObject *standInFor(const PhTypeInfo &type) {
    (void)type;
    return nullptr;
  }

  // Every PhRef to this object reads null from here on.
  //
  // ~PhObject does this too, but as the base destructor it runs last: while a
  // derived destructor is still tearing the object down, a reference to it
  // would hand out a half-destroyed object. Whoever is about to destroy an
  // object (a scene flushing removed nodes) calls this first, so nothing
  // reached from those destructors can resolve its way back in.
  void invalidateRefs();

  // Whose thread this object is touched on: the scene it last joined, set by
  // the scene layer (core knows no scenes). Kept when it leaves -- taken out,
  // it is still touched on the thread that took it, and may be going there.
  // Null is "no one's", run where it is called. Kept in the cell
  // (PhObjectCell), so a reference reads it without touching the object.
  void setAffinity(const void *owner);
  const void *getAffinity() const;

protected:
  void notifyPropertyChanged(std::string_view property = {});

private:
  template <typename> friend class PhRef;
  // A status tells the listeners of the object it belongs to.
  friend class PhStatus;
  // Where this object is, for a PhRef to read: moved along with it, null once
  // it is gone. Only the object writes it.
  std::shared_ptr<const PhObjectCell> _selfCell() const;
};
