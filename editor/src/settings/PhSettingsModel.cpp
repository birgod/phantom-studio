#include "PhSettingsModel.hpp"
#include "PhReflectedProperties.hpp"

#include <PhEngine.hpp>
#include <PhPropertyInfo.hpp>
#include <PhSettingsServer.hpp>
#include <PhTypeInfo.hpp>

namespace {

PhSettingsServer *server() {
  return PhEngine::getInstance().getSubsystem<PhSettingsServer>();
}

// "PhGpuSettings" -> "Gpu": the window already says these are settings.
QString sectionTitle(PhTypeInfo *type) {
  QString name = QString::fromStdString(type->getName());
  if (name.endsWith(QStringLiteral("Settings")))
    name.chop(8);
  return phDisplayTypeName(name);
}

} // namespace

PhSettingsModel::PhSettingsModel(QObject *parent) : QObject(parent) {
  const QVariantList all = sections();
  if (!all.isEmpty())
    _currentSection = all.first().toMap().value("name").toString();
}

PhSettingsModel::~PhSettingsModel() = default;

QVariantList PhSettingsModel::sections() const {
  QVariantList out;
  auto *settings = server();
  if (!settings)
    return out;

  for (PhTypeInfo *type : settings->getSections()) {
    // A section can persist through this layer without being something anyone
    // browses for (panel zoom, window geometry).
    if (!type->metaBool(PhMeta::EditorVisible, true))
      continue;

    QVariantMap section;
    section["name"] = QString::fromStdString(type->getName());
    section["title"] = sectionTitle(type);
    section["category"] =
        QString::fromStdString(type->metaString(PhMeta::Category, "General"));
    section["scope"] = QString::fromStdString(
        std::string(phSettingsScopeName(PhSettingsServer::scopeOf(type))));
    section["domain"] = QString::fromStdString(
        std::string(phSettingsDomainName(PhSettingsServer::domainOf(type))));
    section["description"] =
        QString::fromStdString(type->metaString(PhMeta::Description));
    // A section whose values a property grid cannot express names its own page
    // (a plugin list, a live server status). Empty for almost all of them.
    section["page"] =
        QString::fromStdString(type->metaString(PhMeta::SettingsPage));
    out.append(section);
  }
  return out;
}

PhTypeInfo *PhSettingsModel::currentType() const {
  return _currentSection.isEmpty()
             ? nullptr
             : PhTypeRegistry::getTypeByName(_currentSection.toStdString());
}

void PhSettingsModel::setCurrentSection(const QString &typeName) {
  if (_currentSection == typeName)
    return;
  _currentSection = typeName;
  emit currentSectionChanged();
  emit currentPropertiesChanged();
}

QVariantList PhSettingsModel::properties() const {
  auto *settings = server();
  PhTypeInfo *type = currentType();
  if (!settings || !type)
    return {};

  void *section = settings->getSection(type);
  if (!section)
    return {};

  QVariantList rows = phReflectedPropertiesFor(section, type);
  // A credential is shown masked. The row still carries no special editor of
  // its own: PropertyField picks one from the "secret" metadata the engine
  // already declares, so nothing here knows which properties are secrets.
  return rows;
}

void PhSettingsModel::commit(const QString &property, const QVariant &value) {
  auto *settings = server();
  PhTypeInfo *type = currentType();
  if (!settings || !type)
    return;

  void *section = settings->getSection(type);
  PhPropertyInfo *prop = type->getProperty(property.toStdString());
  if (!section || !prop || prop->isReadOnly())
    return;

  PhVariant converted;
  if (!phVariantFromQVariant(prop->getValue(section), phPlainQmlValue(value),
                             converted))
    return;

  if (!settings->setValue(type, property.toStdString(), converted))
    return;

  // Persist the scope that owns this section, and only that one: a User edit
  // must not rewrite a committed project file as a side effect.
  settings->saveScope(PhSettingsServer::scopeOf(type));

  ++_revision;
  emit currentPropertiesChanged();
}

void PhSettingsModel::resetCurrentSection() {
  auto *settings = server();
  PhTypeInfo *type = currentType();
  if (!settings || !type)
    return;

  settings->resetToDefaults(type);
  settings->saveScope(PhSettingsServer::scopeOf(type));

  ++_revision;
  emit currentPropertiesChanged();
}

void PhSettingsModel::refresh() {
  if (auto *settings = server())
    settings->discoverSections();
  ++_revision;
  emit sectionsChanged();
  emit currentPropertiesChanged();
}
