#pragma once

#include "reflection/PhApi.hpp"
#include "reflection/PhVariant.hpp"

#include <functional>
#include <string>
#include <string_view>

class PhTypeInfo;

// Nearest-first resolution over a reflected type's base-class chain.
//
// Every "type -> behaviour" lookup in the engine goes through this, so a
// declaration on a derived type always beats one on its base and the answer
// never depends on registration order. Behaviour keyed on a type (preview
// kind, browser category, thumbnail provider, drop factory) is metadata or a
// binding resolved from here, not an if-else ladder over type names.
namespace PhTypeChain {

// Visit `type`, then its bases, breadth-first (nearest first). Stops as soon as
// `visit` returns true. Each type is visited once, even under diamond
// inheritance.
PH_API void walk(PhTypeInfo *type,
                 const std::function<bool(PhTypeInfo *)> &visit);
PH_API void walk(const std::string &typeName,
                 const std::function<bool(PhTypeInfo *)> &visit);

// True when `typeName` is `baseName` or derives from it. Tolerates unknown
// names on either side.
PH_API bool derivesFrom(const std::string &typeName, std::string_view baseName);

// Whether an object of `type` is offered where a reference asks for `asked`:
// it is `asked` or derives from it, and no type on the way up to `asked` says
// it is offered only by its own name (PhMeta::OfferedByName). The one answer
// for the property panel's picker, its drops and an agent's candidates.
PH_API bool offeredFor(PhTypeInfo *type, PhTypeInfo *asked);
// Adjust a pointer of type `type` up to `target`, composing the per-level
// base-class casts so multi-level (and multiple) inheritance works. Returns
// null when `target` is not an ancestor. Needed whenever reflection creates an
// object and the caller wants it as a base interface.
PH_API void *upcast(PhTypeInfo *type, PhTypeInfo *target, void *ptr);

} // namespace PhTypeChain
