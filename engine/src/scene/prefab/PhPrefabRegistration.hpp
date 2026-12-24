#pragma once

#include "asset/PhAssetMeta.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/PhSceneMeta.hpp"

// What the prefab components of every kind of node have to say of themselves.
template <typename C, typename Base>
void phRegisterPrefab(const char *type, const char *module) {
  PhType<C>(type)
      .module(module)
      .template constructor<>()
      .template base<Base>()
      .typeMeta(PhMeta::NodePreset, "Prefab")
      .typeMeta(PhMeta::Label, "Prefab")
      .typeMeta(PhMeta::Unique)
      .typeMeta(PhMeta::Description,
                "A prefab of the project, here as its file has it: when that "
                "changes, every place it is used does. What may differ from "
                "one to another is what the prefab lets out.")
      .property("prefab", &C::prefab, &C::setPrefab)
      .meta(PhMeta::Widget, "path")
      .meta(PhMeta::PathFilter, "Prefabs (*.prefab)")
      .meta(PhMeta::Description, "The prefab's file.")
      .property("values", &C::values, &C::setValues)
      .meta(PhMeta::Widget, "parameters")
      .meta(PhMeta::WidgetSource, "parameters")
      .meta(PhMeta::EditorVisibleWhen, "editing")
      .meta(PhMeta::EditorVisibleEquals, PhVariant(false))
      .meta(PhMeta::Description,
            "What is different here, by the names the prefab lets it out "
            "under. What is not given is as in the prefab.")
      .readOnlyProperty("parameters", &C::parameters)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description,
            "What the prefab lets out: a list of {name, type, description, "
            "default, min, max}.")
      .readOnlyProperty("status", &C::status)
      .meta(PhMeta::Description, "Whether the prefab is there, and whole.")
      .property("editing", &C::isEditing, &C::setEditing)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Description,
            "What it shows is there to be changed, for the prefab to be saved "
            "from it. Off again without saving, it is as the prefab has it.")
      .property("controls", &C::controls, &C::setControls)
      .meta(PhMeta::EditorVisible, false)
      .property("contentId", &C::contentId, &C::setContentId)
      .meta(PhMeta::EditorVisible, false)
      .property("exposed", &C::exposed, &C::setExposed)
      .meta(PhMeta::Transient)
      .meta(PhMeta::EditorVisibleWhen, "editing")
      .meta(PhMeta::Description,
            "What each use may have otherwise, one a line: \"title = "
            "@Title.text: in large letters\". A property's own menu adds it, "
            "too.")
      .method("isExposed", &C::isExposed)
      .params({"objectId", "property"})
      .meta(PhMeta::ReadOnly)
      .method("expose", &C::expose)
      .params({"objectId", "property"})
      .meta(PhMeta::Description,
            "While it is edited: lets out a property of something in it.")
      .method("unexpose", &C::unexpose)
      .params({"objectId", "property"})
      .method("savePrefab", &C::savePrefab)
      .meta(PhMeta::Description,
            "While it is edited: writes the prefab's file from what is there, "
            "for every use of it to change. False when it cannot be written.");
}
