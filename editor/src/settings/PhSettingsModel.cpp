#include "settings/PhSettingsModel.hpp"

#include "PhEditor.hpp"
#include "PhEditorExtensions.hpp"
#include "property/PhPropertyEdits.hpp"
#include "property/PhReflectedProperties.hpp"
#include "settings/PhEditorUiState.hpp"
#include <PhEngine.hpp>
#include <plugin/PhPluginServer.hpp>
#include <reflection/PhMeta.hpp>
#include <reflection/PhPropertyInfo.hpp>
#include <reflection/PhTypeInfo.hpp>
#include <settings/PhSettingsMeta.hpp>
#include <settings/PhSettingsServer.hpp>

#include <QMap>
#include <QRegularExpression>
#include <QStringList>
#include <algorithm>
#include <utility>

namespace {

// The page the plugins themselves are on: listed with the plugins' own.
const QString kPlugins = QStringLiteral("Plugins");

// The pages in the order they are listed. A category that is not here -- one
// that is new -- comes after these.
const QStringList &pageOrder() {
  static const QStringList order = {
      "General",       "Editing", "Project", "Rendering", "Audio",
      "Output & Show", "Devices", "AI",      "Export",    "Credentials"};
  return order;
}

// Which page a plugin's category belongs with. Theirs are also what the plugin
// is listed under, and are not all a page.
QString pageOfCategory(const QString &category) {
  if (category == QLatin1String("Hardware"))
    return QStringLiteral("Devices");
  if (category == QLatin1String("Scripting"))
    return QStringLiteral("Editing");
  return category;
}

PhSettingsServer *server() {
  return PhEditor::engine().findSubsystem<PhSettingsServer>();
}

PhPluginServer *pluginServer() {
  return PhEditor::engine().findSubsystem<PhPluginServer>();
}

PhTypeInfo *typeOf(const QString &section) {
  return section.isEmpty() ? nullptr
                           : PhTypeRegistry::findType(section.toStdString());
}

void *instanceOf(const QString &section) {
  auto *settings = server();
  PhTypeInfo *type = typeOf(section);
  return settings && type ? settings->findSection(type) : nullptr;
}

QString pluginTitle(const std::string &id) {
  if (auto *plugins = pluginServer())
    for (const PhPluginInfo &info : plugins->plugins())
      if (info.id == id && !info.name.empty())
        return QString::fromStdString(info.name);
  return phHumanizeName(QString::fromStdString(id));
}

// "GpuSettings" -> "Gpu": the window already says these are settings.
QString sectionTitle(const PhTypeInfo *type, const QString &pluginTitle) {
  const std::string given = type->meta(PhMeta::SettingsTitle);
  if (!given.empty())
    return QString::fromStdString(given);
  QString name = QString::fromStdString(type->name());
  if (name.endsWith(QStringLiteral("Settings")))
    name.chop(8);
  // A plugin's settings named after it are under that name already.
  QString plain = pluginTitle;
  if (!plain.isEmpty() &&
      plain.remove(' ').compare(name, Qt::CaseInsensitive) == 0)
    return QObject::tr("General");
  return phDisplayTypeName(name);
}

bool byTitle(const QVariant &a, const QVariant &b) {
  return a.toMap().value("title").toString().localeAwareCompare(
             b.toMap().value("title").toString()) < 0;
}

// Each word of a query, to be found where a word begins: "no" is not in "know".
std::vector<QRegularExpression> wordsIn(const QString &query) {
  std::vector<QRegularExpression> words;
  for (const QString &word : query.split(QChar(u' '), Qt::SkipEmptyParts))
    words.emplace_back("(?<!\\w)" + QRegularExpression::escape(word),
                       QRegularExpression::CaseInsensitiveOption |
                           QRegularExpression::UseUnicodePropertiesOption);
  return words;
}

bool holdsAll(const QString &text,
              const std::vector<QRegularExpression> &words) {
  return std::ranges::all_of(words, [&](const QRegularExpression &word) {
    return text.contains(word);
  });
}

} // namespace

PhSettingsModel::PhSettingsModel(QObject *parent)
    : QObject(parent), _pages(makePages()) {
  if (!_pages.isEmpty())
    _currentPage = _pages.first().toMap().value("id").toString();
  search();
}

PhSettingsModel::~PhSettingsModel() = default;

QVariantList PhSettingsModel::makePages() const {
  auto *settings = server();
  if (!settings)
    return {};

  // By category and by plugin, each in the order of its key.
  QMap<QString, QVariantList> byCategory, byPlugin;
  // The plugins with something to set about a page's subject.
  QMap<QString, QStringList> related;
  const auto *extensions = PhEditor::instance().extensions();
  const auto *plugins = pluginServer();

  for (PhTypeInfo *type : settings->sectionTypes()) {
    // A section can persist through this layer without being something anyone
    // browses for (panel zoom, window geometry).
    if (!type->meta(PhMeta::EditorVisible))
      continue;
    // Of a plugin left running that the project does not use.
    if (!PhTypeRegistry::isOffered(type))
      continue;

    const std::string plugin =
        plugins ? plugins->pluginForType(type->name()) : std::string();
    const QString pluginId = QString::fromStdString(plugin);

    QVariantMap section;
    section["name"] = QString::fromStdString(type->name());
    section["title"] =
        sectionTitle(type, plugin.empty() ? QString() : pluginTitle(plugin));
    section["scope"] = QString::fromStdString(
        std::string(phSettingsScopeName(PhSettingsServer::scopeOf(type))));
    section["domain"] = QString::fromStdString(
        std::string(phSettingsDomainName(PhSettingsServer::domainOf(type))));
    section["description"] =
        QString::fromStdString(type->meta(PhMeta::Description));
    // A section whose values a property grid cannot express names its own page
    // (a plugin list, a live server status). Empty for almost all of them.
    // A plugin's page is in its bundle; the engine's are the editor's own.
    const QString page =
        QString::fromStdString(type->meta(PhMeta::SettingsPage));
    section["page"] =
        extensions ? extensions->settingsPageUrl(type->name(), page) : page;

    QString category = QString::fromStdString(type->meta(PhMeta::Category));
    if (category.isEmpty())
      category = pageOrder().first();
    if (plugin.empty()) {
      byCategory[category].append(section);
      continue;
    }
    byPlugin[pluginId].append(section);
    QStringList &about = related[pageOfCategory(category)];
    if (!about.contains(pluginId))
      about.append(pluginId);
  }

  const auto pageOfPlugin = [](const QString &id) { return "plugin:" + id; };
  QVariantList out;
  const auto add = [&](const QString &category) {
    QVariantList sections = byCategory.take(category);
    if (sections.isEmpty())
      return;
    std::ranges::stable_sort(sections, byTitle);
    QVariantList others;
    for (const QString &plugin : related.value(category))
      others.append(QVariantMap{{"id", pageOfPlugin(plugin)},
                                {"title", pluginTitle(plugin.toStdString())}});
    std::ranges::stable_sort(others, byTitle);
    const bool ofPlugins = category == kPlugins;
    out.append(QVariantMap{
        {"id", category},
        {"title", ofPlugins ? QObject::tr("Manage Plugins") : category},
        {"plugin", QString()},
        {"ofPlugins", ofPlugins},
        {"sections", sections},
        {"related", ofPlugins ? QVariantList() : others}});
  };
  for (const QString &category : pageOrder())
    add(category);
  for (const QString &category : byCategory.keys())
    if (category != kPlugins)
      add(category);
  add(kPlugins);

  QVariantList ofPlugins;
  for (auto it = byPlugin.begin(); it != byPlugin.end(); ++it) {
    std::ranges::stable_sort(it.value(), byTitle);
    ofPlugins.append(QVariantMap{{"id", pageOfPlugin(it.key())},
                                 {"title", pluginTitle(it.key().toStdString())},
                                 {"plugin", it.key()},
                                 {"ofPlugins", true},
                                 {"sections", it.value()},
                                 {"related", QVariantList()}});
  }
  std::ranges::stable_sort(ofPlugins, byTitle);
  return out + ofPlugins;
}

void PhSettingsModel::setCurrentPage(const QString &id) {
  if (_currentPage == id)
    return;
  _currentPage = id;
  emit currentPageChanged();
  search();
}

void PhSettingsModel::setQuery(const QString &query) {
  if (_query == query)
    return;
  _query = query;
  emit queryChanged();
  search();
}

void PhSettingsModel::showSection(const QString &section) {
  for (const QVariant &page : std::as_const(_pages))
    for (const QVariant &each : page.toMap().value("sections").toList())
      if (each.toMap().value("name").toString() == section) {
        setQuery({});
        setCurrentPage(page.toMap().value("id").toString());
        emit sectionAsked(section);
        return;
      }
}

const std::vector<PhSettingsModel::Words> &
PhSettingsModel::wordsOf(const QString &section) {
  const auto known = _words.constFind(section);
  if (known != _words.constEnd())
    return *known;
  std::vector<Words> words;
  // Without what can be chosen: a search would ask every service for it.
  for (const QVariant &row :
       phReflectedPropertiesFor(instanceOf(section), typeOf(section),
                                /*withOptions=*/false)) {
    const QVariantMap fields = row.toMap();
    const QVariantMap meta = fields.value("meta").toMap();
    const QString name = fields.value("name").toString();
    const QString label =
        fields.value("label", meta.value("label", name)).toString();
    // As it is shown, and as a script or a file names it.
    QStringList text = {phHumanizeName(label), name,
                        meta.value("description").toString()};
    for (const QVariant &choice : fields.value("enumValues").toList())
      text.append(phHumanizeName(choice.toMap().value("name").toString()));
    words.push_back({name, text.join('\n')});
  }
  return *_words.insert(section, std::move(words));
}

void PhSettingsModel::search() {
  const std::vector<QRegularExpression> wanted = wordsIn(_query);
  QVariantList shown;
  QVariantMap found;
  for (const QVariant &each : std::as_const(_pages)) {
    QVariantMap page = each.toMap();
    const QString id = page.value("id").toString();
    if (wanted.empty()) {
      if (id == _currentPage)
        shown.append(page);
      continue;
    }

    QVariantList sections;
    int count = 0;
    for (const QVariant &one : page.value("sections").toList()) {
      QVariantMap section = one.toMap();
      const QString name = section.value("name").toString();
      QString names = page.value("title").toString() + '\n' +
                      section.value("title").toString() + '\n' +
                      phHumanizeName(name) + '\n' + name + '\n';
      // A plugin without settings of its own is found where it is turned on.
      if (id == kPlugins)
        if (const auto *plugins = pluginServer())
          for (const PhPluginInfo &info : plugins->plugins())
            names += QString::fromStdString(info.name + "\n" + info.id + "\n");

      QStringList rows;
      for (const Words &words : wordsOf(name))
        if (holdsAll(names + words.text, wanted))
          rows.append(words.property);
      // Found by what is said about all of it.
      if (rows.isEmpty() &&
          holdsAll(names + section.value("description").toString(), wanted))
        for (const Words &words : wordsOf(name))
          rows.append(words.property);
      else if (rows.isEmpty())
        continue;
      section["rows"] = rows;
      sections.append(section);
      // One with a page of its own is a single thing to go to.
      count += section.value("page").toString().isEmpty()
                   ? std::max(1, static_cast<int>(rows.size()))
                   : 1;
    }
    if (sections.isEmpty())
      continue;
    page["sections"] = sections;
    page["related"] = QVariantList();
    shown.append(page);
    found[id] = count;
  }
  // The same as before is left alone: what is drawn is made anew with it, and
  // a page that holds something (which tab, where it is scrolled) would lose
  // it each time a plugin is turned on.
  if (shown == _shown && found == _found)
    return;
  _shown = std::move(shown);
  _found = std::move(found);
  emit shownChanged();
}

QVariantList PhSettingsModel::properties(const QString &section) const {
  // A credential is shown masked. The row still carries no special editor of
  // its own: PropertyField picks one from the "secret" metadata the engine
  // already declares, so nothing here knows which properties are secrets.
  return phReflectedPropertiesFor(instanceOf(section), typeOf(section));
}

QVariantMap PhSettingsModel::property(const QString &section,
                                      const QString &name) const {
  for (const QVariant &row : properties(section))
    if (QVariantMap fields = row.toMap();
        fields.value("name").toString() == name)
      return fields;
  return {};
}

void PhSettingsModel::commit(const QString &section, const QString &property,
                             const QVariant &value) {
  PhTypeInfo *type = typeOf(section);
  void *instance = instanceOf(section);
  PhPropertyInfo *prop =
      type ? type->findProperty(property.toStdString()) : nullptr;
  if (!instance || !prop || prop->isReadOnly())
    return;

  PhVariant converted;
  if (!phVariantFromQVariant(prop->getValue(instance), phPlainQmlValue(value),
                             converted))
    return;
  store(section, property, converted);
}

void PhSettingsModel::appendListElement(const QString &section,
                                        const QString &property,
                                        const QVariant &value) {
  store(section, property,
        phListResized(instanceOf(section), typeOf(section),
                      property.toStdString(), /*append=*/true, -1,
                      phListRowFromQml(value)));
}

void PhSettingsModel::removeListElementAt(const QString &section,
                                          const QString &property, int index) {
  store(section, property,
        phListResized(instanceOf(section), typeOf(section),
                      property.toStdString(), /*append=*/false, index));
}

void PhSettingsModel::moveListElement(const QString &section,
                                      const QString &property, int from,
                                      int to) {
  store(section, property,
        phListMoved(instanceOf(section), typeOf(section),
                    property.toStdString(), from, to));
}

void PhSettingsModel::setListElementValue(const QString &section,
                                          const QString &property, int index,
                                          const QVariant &value) {
  const QVariant plain = phPlainQmlValue(value);
  store(section, property,
        phListElementFromQml(instanceOf(section), typeOf(section),
                             property.toStdString(), index, plain,
                             phReferredByRowEdit(plain)));
}

void PhSettingsModel::setListElementKey(const QString &section,
                                        const QString &property, int index,
                                        const QString &key) {
  store(section, property,
        phListKeyRenamed(instanceOf(section), typeOf(section),
                         property.toStdString(), index, key.toStdString()));
}

void PhSettingsModel::store(const QString &section, const QString &property,
                            const std::optional<PhVariant> &value) {
  auto *settings = server();
  PhTypeInfo *type = typeOf(section);
  if (!settings || !type || !value)
    return;
  if (!settings->setValue(type, property.toStdString(), *value))
    return;
  // Mid-gesture the rows stay as they are: rebuilding them would take the
  // slider out from under the drag.
  if (_editDepth > 0) {
    _unsavedSection = section;
    return;
  }
  persist(section);
}

void PhSettingsModel::persist(const QString &section) {
  auto *settings = server();
  PhTypeInfo *type = typeOf(section);
  if (!settings || !type)
    return;
  // Persist the scope that owns this section, and only that one: a User edit
  // must not rewrite a committed project file as a side effect.
  settings->saveScope(PhSettingsServer::scopeOf(type));
  // Another choice may show other properties.
  _words.remove(section);
  emit sectionChanged(section);
}

void PhSettingsModel::beginEdit() { ++_editDepth; }

void PhSettingsModel::endEdit() {
  if (_editDepth == 0 || --_editDepth > 0)
    return;
  if (const QString section = std::exchange(_unsavedSection, {});
      !section.isEmpty())
    persist(section);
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

void PhSettingsModel::resetSection(const QString &section) {
  auto *settings = server();
  PhTypeInfo *type = typeOf(section);
  if (!settings || !type)
    return;
  settings->resetToDefaults(type);
  persist(section);
}

void PhSettingsModel::refresh() {
  if (auto *settings = server())
    settings->discoverSections();
  _words.clear();
  if (QVariantList pages = makePages(); pages != _pages) {
    _pages = std::move(pages);
    emit pagesChanged();
  }
  const auto isCurrent = [this](const QVariant &page) {
    return page.toMap().value("id").toString() == _currentPage;
  };
  // Its plugin is gone.
  if (!_pages.isEmpty() && std::ranges::none_of(_pages, isCurrent)) {
    _currentPage = _pages.first().toMap().value("id").toString();
    emit currentPageChanged();
  }
  search();
  for (const QVariant &page : std::as_const(_shown))
    for (const QVariant &section : page.toMap().value("sections").toList())
      emit sectionChanged(section.toMap().value("name").toString());
}
