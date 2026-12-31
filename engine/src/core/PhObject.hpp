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

class PhAbsentValues;
class PhObject;
class PhObjectExpressions;
class PhObjectScript;
class PhPreviewValues;
class PhTypeInfo;

struct PH_API PhPropertyChangeEvent {
  PhObject *object = nullptr;
  std::string propertyPath;
  uint64_t revision = 0;
};

class PH_API PhObject {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhObject();
  explicit PhObject(std::string id);
  virtual ~PhObject();

  // Its address is who it is: what watches it, scripts it or is owned by it
  // points back at it. Hand the ownership (a smart pointer) over instead.
  PhObject(const PhObject &) = delete;
  PhObject &operator=(const PhObject &) = delete;

  const std::string &id() const;
  void setId(std::string id);

  // --- Script ---------------------------------------------------------------
  //
  // Any object can run a script. Null for one that never had any, which is
  // nearly all of them: what a script is, and putting one here, is the
  // scripting layer's (PhScriptHost).
  //
  // This is what makes `typeInfo()` below able to answer with a type that
  // has no C++ class: the script's.
  PhObjectScript *script() const;
  void setScript(std::unique_ptr<PhObjectScript> script);

  // Rebind the script after its source changed.
  //
  // Only the class binding, unless something is already running: pointing an
  // object at a different script must not start executing it. False when there
  // is no script, or when the class is unknown.
  bool reloadScript();

  // The script class this object is bound to changed: bound, reloaded with a
  // different shape, or dropped. Objects whose own shape comes from the class
  // rebuild it here -- a graph node's ports are declared by the script, and a
  // reload that renames one has to reach the node.
  //
  // Not a script hook: this is the engine telling itself, and no script sees
  // it. Called by the script, which is the one place a binding changes.
  virtual void onScriptClassChanged();
  // It has a script now, with a class or not yet: what is asked only of those
  // that do something may have to ask it, too. Not a script hook either.
  virtual void onScriptGiven() {}

  // The reflected type of this instance. Every reflection-driven path --
  // serialization, the property panel, the AI tools, the bindings -- resolves a
  // type through here, which is what lets an object report a type that has no
  // C++ class behind it: a script class registered at runtime overrides this
  // and the whole stack follows without knowing that scripts exist.
  virtual PhTypeInfo *typeInfo() const;

  std::string typeName() const;
  bool isInstanceOf(const std::string &typeName) const;
  PhVariant getProperty(const std::string &name) const;
  bool setProperty(const std::string &name, const PhVariant &value);
  PhVariant invoke(const std::string &name,
                   const std::vector<PhVariant> &args = {});
  const std::string &name() const;
  void setName(const std::string &name);

  uint64_t propertyRevision() const;
  // Which of all objects made in this run it is: unlike its id and its
  // address, no other has or will have the same.
  uint64_t serial() const;
  PhSignal<PhPropertyChangeEvent> &propertyChanged();

  // What the file held that this run cannot make, carried for serialization to
  // write back. Null when there is none, which is nearly always; what it is
  // and putting it here are the serialization layer's.
  PhAbsentValues *absentValues() const;
  void setAbsentValues(std::shared_ptr<PhAbsentValues> values);

  // The formulas its properties are worked out from. Null when it has none,
  // which is nearly always; what they are and putting them here are
  // PhObjectExpressions'.
  PhObjectExpressions *expressions() const;
  void setExpressions(std::shared_ptr<PhObjectExpressions> expressions);

  // What its properties are while a clip is only being looked at on it. Null
  // when none is; PhPreviewValues keeps them here.
  PhPreviewValues *previewValues() const;
  void setPreviewValues(std::shared_ptr<PhPreviewValues> values);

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
  // Every PhRef to `before`, one of the same type that this object is put in
  // the place of, is to this one from here on; `before` has none left. What is
  // built anew -- the nodes of a model whose file was read again -- goes on
  // being what a selection, an undo or a constraint was about.
  void takeRefsOf(PhObject &before);

  // Whose thread this object is touched on: the scene it last joined, set by
  // the scene layer (core knows no scenes). Kept when it leaves -- taken out,
  // it is still touched on the thread that took it, and may be going there.
  // Null is "no one's", run where it is called. Kept in the cell
  // (PhObjectCell), so a reference reads it without touching the object.
  void setAffinity(const void *owner);
  const void *affinity() const;

protected:
  // `above` is what comes before it in the path.
  void notifyPropertyChanged(std::string_view property = {},
                             std::string_view above = {});
  // It did so, before those who listen to propertyChanged() hear of it: for the
  // object's own, and what it is a part of. On whichever thread that was.
  virtual void onPropertyChanged(std::string_view /*property*/,
                                 std::string_view /*above*/) {}
  // For who asks which objects changed (PhObjectChanges), where it is no
  // property that did.
  void noteChange() const;

private:
  template <typename> friend class PhRef;
  // A status tells the listeners of the object it belongs to.
  friend class PhStatus;
  // Where this object is, for a PhRef to read: null once it is gone. Only the
  // object writes it.
  std::shared_ptr<const PhObjectCell> _selfCell() const;
};
