#pragma once

#include "asset/PhAssetMeta.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/PhSceneMeta.hpp"
#include "scene/prefab/PhPrefabRows.hpp"

// What the Replicators of every kind of node have to say of themselves; what
// is a kind's own is added to what comes back.
template <typename C, typename Base>
PhType<C> phRegisterReplicator(const char *name, const char *module) {
  PhType<C> type(name);
  type.module(module)
      .template constructor<>()
      .template base<Base>()
      .typeMeta(PhMeta::NodePreset, "Replicator")
      .typeMeta(PhMeta::Label, "Replicator")
      .typeMeta(PhMeta::Unique)
      .typeMeta(PhMeta::Description,
                "A prefab once for every row of a Table. What the prefab lets "
                "out is as the row has it, in the column of the same name. As "
                "rows come and go so do these; the others go on as they were.")
      .property("prefab", &C::prefab, &C::setPrefab)
      .meta(PhMeta::Widget, "path")
      .meta(PhMeta::PathFilter, "Prefabs (*.prefab)")
      .meta(PhMeta::Description, "What each row is.")
      .property("table", &C::table, &C::setTable)
      .meta(PhMeta::Description,
            "The Table there is one for each row of. It is followed as it "
            "changes.")
      .property("key", &C::key, &C::setKey)
      .meta(PhMeta::OptionsMethod, "columnOptions")
      .meta(PhMeta::Description,
            "The column a row is known by, a name or a number of its own: "
            "wherever it goes in the table and whatever else changes in it, "
            "it is the same one. Empty goes by all that is in a row.")
      .property("limit", &C::limit, &C::setLimit)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, PhPrefabRows::kMost)
      .meta(PhMeta::Description, "Rows after so many are left out.")
      .readOnlyProperty("count", &C::count)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Description, "How many there are now.")
      .readOnlyProperty("status", &C::status)
      .meta(PhMeta::Description, "How many there are, or why there are none.")
      .method("columnOptions", &C::columnOptions)
      .meta(PhMeta::ReadOnly);
  return type;
}
