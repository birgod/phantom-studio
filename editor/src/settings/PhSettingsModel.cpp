#include "settings/PhSettingsModel.hpp"

#include "PhEditor.hpp"
#include "PhEditorExtensions.hpp"
#include "property/PhPropertyEdits.hpp"
#include "property/PhReflectedProperties.hpp"
#include "settings/PhEditorUiState.hpp"
#include <PhEngine.hpp>
#include <reflection/PhPropertyInfo.hpp>
#include <reflection/PhTypeInfo.hpp>
#include <settings/PhSettingsServer.hpp>

#include <utility>

namespace {

PhSettingsServer *server() {
  return PhEngine::getInstance().getSubsystem<PhSettingsServer>();
}

// "GpuSettings" -> "Gpu": the window already says these are settings.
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
    // A plugin's page is in its bundle; the engine's are the editor's own.
    const QString page =
        QString::fromStdString(type->metaString(PhMeta::SettingsPage));
    const auto *extensions = PhEditor::getInstance().extensions();
    section["page"] =
        extensions ? extensions->settingsPageUrl(type->getName(), page) : page;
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

void *PhSettingsModel::currentSectionPtr() const {
  auto *settings = server();
  PhTypeInfo *type = currentType();
  return settings && type ? settings->getSection(type) : nullptr;
}

void PhSettingsModel::commit(const QString &property, const QVariant &value) {
  PhTypeInfo *type = currentType();
  void *section = currentSectionPtr();
  PhPropertyInfo *prop =
      type ? type->getProperty(property.toStdString()) : nullptr;
  if (!section || !prop || prop->isReadOnly())
    return;

  PhVariant converted;
  if (!phVariantFromQVariant(prop->getValue(section), phPlainQmlValue(value),
                             converted))
    return;
  store(property, converted);
}

void PhSettingsModel::appendListElement(const QString &property) {
  store(property, phListResized(currentSectionPtr(), currentType(),
                                property.toStdString(), /*append=*/true, -1));
}

void PhSettingsModel::removeListElementAt(const QString &property, int index) {
  store(property,
        phListResized(currentSectionPtr(), currentType(),
                      property.toStdString(), /*append=*/false, index));
}

void PhSettingsModel::setListElementValue(const QString &property, int index,
                                          const QVariant &value) {
  store(property, phListElementFromQml(currentSectionPtr(), currentType(),
                                       property.toStdString(), index,
                                       phPlainQmlValue(value)));
}

void PhSettingsModel::setListElementKey(const QString &property, int index,
                                        const QString &key) {
  store(property,
        phListKeyRenamed(currentSectionPtr(), currentType(),
                         property.toStdString(), index, key.toStdString()));
}

void PhSettingsModel::store(const QString &property,
                            const std::optional<PhVariant> &value) {
  auto *settings = server();
  PhTypeInfo *type = currentType();
  if (!settings || !type || !value)
    return;
  if (!settings->setValue(type, property.toStdString(), *value))
    return;
  // Mid-gesture the rows stay as they are: rebuilding them would take the
  // slider out from under the drag.
  if (_editDepth > 0) {
    _unsavedType = type;
    return;
  }
  persist(type);
}

void PhSettingsModel::persist(PhTypeInfo *type) {
  // Persist the scope that owns this section, and only that one: a User edit
  // must not rewrite a committed project file as a side effect.
  server()->saveScope(PhSettingsServer::scopeOf(type));
  ++_revision;
  emit currentPropertiesChanged();
}

void PhSettingsModel::beginEdit() { ++_editDepth; }

void PhSettingsModel::endEdit() {
  if (_editDepth == 0 || --_editDepth > 0)
    return;
  if (PhTypeInfo *type = std::exchange(_unsavedType, nullptr); type && server())
    persist(type);
}

double PhSettingsModel::labelRatio() const {
  const auto *ui = phUiState();
  return ui ? ui->settingsLabelRatio : -1.0;
}

void PhSettingsModel::setLabelRatio(double ratio) {
  auto *ui = phUiState();
  if (!ui || ui->settingsLabelRatio == ratio)
    return;
  ui->settingsLabelRatio = ratio;
  phPersistUiState();
  emit labelRatioChanged();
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
