#include "settings/PhTagColors.hpp"

#include "PhEditor.hpp"
#include "theme/PhTheme.hpp"
#include <PhEngine.hpp>
#include <reflection/PhReflection.hpp>
#include <settings/PhSettingsMeta.hpp>
#include <settings/PhSettingsServer.hpp>

#include <QMetaObject>

namespace {

// In the order they are offered. None is near the theme's `warning`, which a
// tag has that no node has.
struct Choice {
  const char *name;
  const char *label;
};
constexpr Choice kChoices[] = {
    {"red", QT_TRANSLATE_NOOP("PhTagColors", "Red")},
    {"orange", QT_TRANSLATE_NOOP("PhTagColors", "Orange")},
    {"green", QT_TRANSLATE_NOOP("PhTagColors", "Green")},
    {"teal", QT_TRANSLATE_NOOP("PhTagColors", "Teal")},
    {"sky", QT_TRANSLATE_NOOP("PhTagColors", "Sky")},
    {"blue", QT_TRANSLATE_NOOP("PhTagColors", "Blue")},
    {"purple", QT_TRANSLATE_NOOP("PhTagColors", "Purple")},
    {"pink", QT_TRANSLATE_NOOP("PhTagColors", "Pink")},
};

QString shade(const PhTheme &theme, const QString &name) {
  const QColor color = theme.color("tag." + name);
  return color.isValid() ? color.name() : QString();
}

} // namespace

PhTagColors::PhTagColors(const PhTheme &theme) : _theme(theme) {
  connect(&theme, &PhTheme::changed, this, &PhTagColors::changed);
  _settingsCallback =
      PhEditor::engine().getSubsystem<PhSettingsServer>().changed().connect(
          [this](const PhSettingsChangedEvent &event) {
            // On the thread that set it, which may be an agent's.
            if (event.type == PhTypeRegistry::getType<PhTagSettings>())
              QMetaObject::invokeMethod(this, &PhTagColors::changed,
                                        Qt::AutoConnection);
          });
}

PhTagColors::~PhTagColors() {
  if (auto *settings = PhEditor::engine().findSubsystem<PhSettingsServer>())
    settings->changed().disconnect(_settingsCallback);
}

QVariantMap PhTagColors::all() const {
  QVariantMap all;
  if (const auto *settings = PhSettingsServer::section<PhTagSettings>())
    for (const auto &[tag, name] : settings->colors)
      // One that only a later version knows is none.
      if (const QString color = shade(_theme, QString::fromStdString(name));
          !color.isEmpty())
        all.insert(QString::fromStdString(tag), color);
  return all;
}

QVariantList PhTagColors::choices(const QString &tag) const {
  QString current;
  if (const auto *settings = PhSettingsServer::section<PhTagSettings>())
    if (const auto at = settings->colors.find(tag.toStdString());
        at != settings->colors.end())
      current = QString::fromStdString(at->second);
  QVariantList choices{QVariantMap{{"name", ""},
                                   {"label", tr("None")},
                                   {"color", ""},
                                   {"isCurrent", current.isEmpty()}}};
  for (const Choice &each : kChoices)
    choices << QVariantMap{{"name", each.name},
                           {"label", tr(each.label)},
                           {"color", shade(_theme, each.name)},
                           {"isCurrent", current == each.name}};
  return choices;
}

void PhTagColors::set(const QString &tag, const QString &name) {
  auto *settings = PhSettingsServer::section<PhTagSettings>();
  if (!settings || tag.isEmpty())
    return;
  auto colors = settings->colors;
  if (name.isEmpty())
    colors.erase(tag.toStdString());
  else
    colors[tag.toStdString()] = name.toStdString();
  if (colors == settings->colors)
    return;
  settings->colors = std::move(colors);
  auto &server = PhEditor::engine().getSubsystem<PhSettingsServer>();
  server.notifyChanged(PhTypeRegistry::getType<PhTagSettings>(), "colors");
  server.saveScope(PhSettingsScope::Project);
}

PH_REGISTRATION {
  PhType<PhTagSettings>("TagSettings")
      .module("Editor")
      .base<PhSettings>()
      .constructor<>()
      .typeMeta(PhMeta::SettingsScope, "Project")
      .typeMeta(PhMeta::SettingsDomain, "Editor")
      .typeMeta(PhMeta::Category, "Project")
      // Given where a tag is, from its menu.
      .typeMeta(PhMeta::EditorVisible, false)
      .property("colors", &PhTagSettings::colors)
      .meta(PhMeta::Description,
            "The colours of tags in the editor, by tag: red, orange, green, "
            "teal, sky, blue, purple or pink. One not named here has none.");
}
