#include "onlineassets/PhOnlineAssetsModel.hpp"

#include "PhEditor.hpp"
#include "asset/PhAssetOrigins.hpp"
#include "onlineassets/PhWorkLine.hpp"
#include "settings/PhEditorUiState.hpp"
#include <PhEngine.hpp>
#include <asset/PhAssetServer.hpp>
#include <asset/PhAssetSourceServer.hpp>
#include <core/PhLog.hpp>
#include <os/PhFile.hpp>
#include <os/PhFilePath.hpp>
#include <PhProject.hpp>

#include <QCoreApplication>
#include <QEvent>
#include <QPointer>
#include <QUrl>
#include <QWidget>
#include <algorithm>
#include <array>
#include <optional>
#include <utility>

namespace {

// How many pictures are fetched side by side.
constexpr int kPictureLines = 4;
constexpr int kTypingPauseMs = 300;

PhAssetSourceServer *server() {
  return PhEditor::engine().findSubsystem<PhAssetSourceServer>();
}

std::string projectRoot() {
  const PhProject *project = PhEditor::engine().project();
  return project ? project->root() : std::string();
}

// Runs on the GUI thread, and only while `self` is alive.
template <typename F> void post(QPointer<PhOnlineAssetsModel> self, F f) {
  QMetaObject::invokeMethod(
      QCoreApplication::instance(),
      [self = std::move(self), f = std::move(f)]() mutable {
        if (self)
          f(*self);
      },
      Qt::QueuedConnection);
}

QString kindName(PhOnlineAssetKind kind) {
  switch (kind) {
  case PhOnlineAssetKind::Model:
    return QStringLiteral("Model");
  case PhOnlineAssetKind::Material:
    return QStringLiteral("Material");
  case PhOnlineAssetKind::Environment:
    return QStringLiteral("Environment");
  }
  return {};
}

std::optional<PhOnlineAssetKind> kindCalled(const QString &name) {
  for (const auto kind : {PhOnlineAssetKind::Model, PhOnlineAssetKind::Material,
                          PhOnlineAssetKind::Environment})
    if (kindName(kind) == name)
      return kind;
  return std::nullopt;
}

constexpr std::array<std::pair<PhOnlineAssetSort, const char *>, 4> kSorts = {
    {{PhOnlineAssetSort::Relevance, "Relevance"},
     {PhOnlineAssetSort::Popular, "Popular"},
     {PhOnlineAssetSort::Newest, "Newest"},
     {PhOnlineAssetSort::Name, "Name"}}};

QString sortName(PhOnlineAssetSort sort) {
  for (const auto &[each, name] : kSorts)
    if (each == sort)
      return QString::fromLatin1(name);
  return {};
}

std::optional<PhOnlineAssetSort> sortCalled(const QString &name) {
  for (const auto &[sort, each] : kSorts)
    if (name == QLatin1String(each))
      return sort;
  return std::nullopt;
}

// What PhEditorUiState::agreedAssetLicenses has of one.
std::string agreementTo(const PhRestrictedLicense &license) {
  return license.name + " " + license.version;
}

QString fromText(const std::string &text) {
  return QString::fromStdString(text);
}

// As the asset browser knows it, which goes from the project's folder as that
// is given: the assets are kept by where they really are (/var is /private/var
// on macOS, and a short 8.3 name a long one on Windows).
QString inProject(const std::string &path) {
  return fromText(PhFile::resolvePath(PhFilePath::shorten(path)));
}

} // namespace

PhOnlineAssetsModel::PhOnlineAssetsModel(QObject *parent)
    : QAbstractListModel(parent), _asking(std::make_unique<PhWorkLine>()),
      _sorting(std::make_unique<PhWorkLine>()),
      _choosing(std::make_unique<PhWorkLine>()),
      _downloading(std::make_unique<PhWorkLine>()) {
  for (int i = 0; i < kPictureLines; ++i)
    _picturing.push_back(std::make_unique<PhWorkLine>());
  _typing.setSingleShot(true);
  _typing.setInterval(kTypingPauseMs);
  connect(&_typing, &QTimer::timeout, this, &PhOnlineAssetsModel::refresh);
  // Told on the main thread, which is this one: a project's plugins come and go
  // with it.
  if (auto *sources = server())
    _connection =
        sources->changed().connect([this](const auto &) { readSources(); });
  _looking.setSingleShot(true);
  _looking.setInterval(0);
  connect(&_looking, &QTimer::timeout, this, &PhOnlineAssetsModel::readProject);
  const auto note = [this](const auto &) { noteProject(); };
  if (auto *assets = PhEditor::engine().findSubsystem<PhAssetServer>())
    _assetsConnection = assets->changed().connect(note);
  _openedConnection = PhEditor::engine().projectOpened().connect(note);
  _closingConnection = PhEditor::engine().projectClosing().connect(note);
  readSources();
  readProject();
}

PhOnlineAssetsModel::~PhOnlineAssetsModel() {
  if (auto *sources = server())
    sources->changed().disconnect(_connection);
  auto &engine = PhEditor::engine();
  if (auto *assets = engine.findSubsystem<PhAssetServer>())
    assets->changed().disconnect(_assetsConnection);
  engine.projectOpened().disconnect(_openedConnection);
  engine.projectClosing().disconnect(_closingConnection);
}

int PhOnlineAssetsModel::rowCount(const QModelIndex &parent) const {
  return parent.isValid() ? 0 : static_cast<int>(_rows.size());
}

QVariant PhOnlineAssetsModel::data(const QModelIndex &index, int role) const {
  if (!index.isValid() || index.row() >= rowCount())
    return {};
  const Row &row = _rows[static_cast<size_t>(index.row())];
  switch (role) {
  case IdRole:
    return fromText(row.asset.id);
  case Qt::DisplayRole:
  case NameRole:
    return fromText(row.asset.name);
  case KindRole:
    return kindName(row.asset.kind);
  case PictureRole:
    return row.picture;
  case ProtectedRole:
    return row.asset.origin.isProtected;
  case NonCommercialRole:
    return row.asset.origin.isNonCommercial;
  case RestrictedRole:
    return row.asset.origin.isRestricted();
  case LicenseRole:
    return PhAssetOrigins::licenseLabel(row.asset.origin);
  case InProjectRole:
    return broughtOf(row.asset) != nullptr;
  default:
    return {};
  }
}

QHash<int, QByteArray> PhOnlineAssetsModel::roleNames() const {
  return {{IdRole, "assetId"},
          {NameRole, "name"},
          {KindRole, "kind"},
          {PictureRole, "picture"},
          {ProtectedRole, "isProtected"},
          {NonCommercialRole, "isNonCommercial"},
          {RestrictedRole, "isRestricted"},
          {LicenseRole, "license"},
          {InProjectRole, "isInProject"}};
}

bool PhOnlineAssetsModel::canFetchMore(const QModelIndex &parent) const {
  return !parent.isValid() && _state == "ready" &&
         (!_isTotalKnown || _next < static_cast<size_t>(_total));
}

void PhOnlineAssetsModel::fetchMore(const QModelIndex &parent) {
  if (canFetchMore(parent))
    ask(_next);
}

void PhOnlineAssetsModel::readSources() {
  QStringList names;
  const auto all =
      server() ? server()->sources() : std::vector<PhAssetSourceInfo>{};
  for (const PhAssetSourceInfo &source : all)
    names << fromText(source.name);
  const QString before = _source;
  _sources = names;
  if (!names.contains(_source))
    _source = names.value(0);
  _credit.clear();
  _website.clear();
  _restricted = {};
  _kinds.clear();
  _licenses.clear();
  _sorts.clear();
  _hasRealSizes = true;
  _settingsSection.clear();
  for (const PhAssetSourceInfo &source : all) {
    if (fromText(source.name) != _source)
      continue;
    _credit = fromText(source.credit);
    _website = fromText(source.website);
    _restricted = source.restrictedLicense;
    _kinds << QString();
    for (const PhOnlineAssetKind kind : source.kinds)
      _kinds << kindName(kind);
    _licenses = source.licenses;
    for (const PhOnlineAssetSort sort : source.sorts)
      _sorts << sortName(sort);
    _hasRealSizes = source.hasRealSizes;
    _settingsSection = fromText(source.settingsSection);
  }
  if (!_kinds.contains(_kind))
    _kind.clear();
  // Each site has categories of its own; a licence and an order, many have.
  if (_source != before)
    _category.clear();
  if (std::ranges::none_of(licenses(), [this](const QVariant &each) {
        return each.toMap()["id"] == _license;
      }))
    _license.clear();
  if (!_sorts.contains(_sort))
    _sort = _sorts.value(0);
  emit sourcesChanged();
  emit queryChanged(); // withRestricted is the source's
  emit categoriesChanged();
  if (_source != before) {
    choose({});
    refresh();
  }
}

void PhOnlineAssetsModel::noteProject() {
  post(this, [](PhOnlineAssetsModel &model) { model._looking.start(); });
}

void PhOnlineAssetsModel::readProject() {
  decltype(_brought) now;
  if (server())
    for (const PhBroughtAsset &each : server()->brought())
      now[{each.origin.provider, each.origin.id, each.kind}].insert(
          each.origin.variant);
  if (now == _brought)
    return;
  _brought = std::move(now);
  if (!_rows.empty())
    emit dataChanged(index(0), index(rowCount() - 1), {InProjectRole});
  emit chosenChanged();
}

const std::set<std::string> *
PhOnlineAssetsModel::broughtOf(const PhOnlineAsset &asset) const {
  const auto found =
      _brought.find({asset.origin.provider, asset.origin.id, asset.kind});
  return found == _brought.end() ? nullptr : &found->second;
}

void PhOnlineAssetsModel::setSource(const QString &source) {
  if (source == _source || !_sources.contains(source))
    return;
  _source = source;
  _category.clear();
  choose({});
  readSources();
  refresh();
}

QVariantMap PhOnlineAssetsModel::restrictedLicense() const {
  if (_restricted.name.empty())
    return {};
  return {{"name", fromText(_restricted.name)},
          {"version", fromText(_restricted.version)},
          {"url", fromText(_restricted.url)},
          {"terms", fromText(_restricted.terms)},
          {"isProtected", _restricted.isProtected},
          {"isNonCommercial", _restricted.isNonCommercial}};
}

bool PhOnlineAssetsModel::withRestricted() const {
  const PhEditorUiState *state = phUiState();
  return state && !_restricted.name.empty() &&
         std::ranges::count(state->agreedAssetLicenses,
                            agreementTo(_restricted)) > 0;
}

void PhOnlineAssetsModel::agreeToLicense() {
  PhEditorUiState *state = phUiState();
  if (!state || _restricted.name.empty() || withRestricted())
    return;
  state->agreedAssetLicenses.push_back(agreementTo(_restricted));
  phPersistUiState();
  emit queryChanged();
  refresh();
}

void PhOnlineAssetsModel::leaveRestrictedOut() {
  if (!withRestricted())
    return;
  std::erase(phUiState()->agreedAssetLicenses, agreementTo(_restricted));
  phPersistUiState();
  if (_chosen && _chosen->origin.isRestricted())
    choose({});
  if (std::ranges::any_of(_licenses, [this](const auto &each) {
        return each.isRestricted && fromText(each.id) == _license;
      }))
    _license.clear();
  emit queryChanged();
  refresh();
}

void PhOnlineAssetsModel::setKind(const QString &kind) {
  if (kind == _kind)
    return;
  _kind = kind;
  _category.clear();
  emit queryChanged();
  emit categoriesChanged();
  refresh();
}

QVariantList PhOnlineAssetsModel::categories() const {
  QVariantList all;
  if (const auto known = _categories.find({_source, _kind});
      known != _categories.end())
    for (const PhOnlineAssetCategory &each : known->second)
      all << QVariantMap{{"id", fromText(each.id)},
                         {"name", fromText(each.name)}};
  return all;
}

void PhOnlineAssetsModel::setCategory(const QString &id) {
  if (id == _category)
    return;
  _category = id;
  emit queryChanged();
  refresh();
}

QVariantList PhOnlineAssetsModel::licenses() const {
  const bool withAll = withRestricted();
  QVariantList all;
  for (const PhOnlineAssetLicense &each : _licenses)
    if (withAll || !each.isRestricted)
      all << QVariantMap{{"id", fromText(each.id)},
                         {"name", fromText(each.name)}};
  return all.size() > 1 ? all : QVariantList();
}

void PhOnlineAssetsModel::setLicense(const QString &id) {
  if (id == _license)
    return;
  _license = id;
  emit queryChanged();
  refresh();
}

void PhOnlineAssetsModel::setSort(const QString &sort) {
  if (sort == _sort || !_sorts.contains(sort))
    return;
  _sort = sort;
  emit queryChanged();
  refresh();
}

bool PhOnlineAssetsModel::autoScalesModels() const {
  const PhEditorUiState *state = phUiState();
  return !state || state->onlineModelsAutoScale;
}

void PhOnlineAssetsModel::setAutoScalesModels(bool isAuto) {
  PhEditorUiState *state = phUiState();
  if (!state || state->onlineModelsAutoScale == isAuto)
    return;
  state->onlineModelsAutoScale = isAuto;
  phPersistUiState();
  emit modelScaleChanged();
}

double PhOnlineAssetsModel::modelScale() const {
  const PhEditorUiState *state = phUiState();
  return state ? state->onlineModelScale : 1.0;
}

void PhOnlineAssetsModel::setModelScale(double scale) {
  PhEditorUiState *state = phUiState();
  if (!state || !(scale > 0.0) || state->onlineModelScale == scale)
    return;
  state->onlineModelScale = scale;
  phPersistUiState();
  emit modelScaleChanged();
}

void PhOnlineAssetsModel::setSearch(const QString &words) {
  if (words == _search)
    return;
  _search = words;
  emit queryChanged();
  if (!_isUp || _source.isEmpty())
    return;
  ++_question;
  setState(QStringLiteral("searching"));
  _typing.start();
}

void PhOnlineAssetsModel::follow(QWidget *widget) {
  widget->installEventFilter(this);
  if (widget->isVisible() && !_isUp) {
    _isUp = true;
    refresh();
  }
}

bool PhOnlineAssetsModel::eventFilter(QObject *watched, QEvent *event) {
  if (event->type() == QEvent::Show && !_isUp) {
    _isUp = true;
    refresh();
  }
  return QAbstractListModel::eventFilter(watched, event);
}

void PhOnlineAssetsModel::setState(const QString &state, const QString &error) {
  _state = state;
  _error = error;
  emit stateChanged();
}

void PhOnlineAssetsModel::refresh() {
  _typing.stop();
  if (_source.isEmpty()) {
    // The source went, and what it offered with it.
    ++_question;
    showPage({}, 0);
    setState({});
    return;
  }
  if (_isUp) {
    ask(0);
    askCategories();
  }
}

void PhOnlineAssetsModel::askCategories() {
  const std::pair of(_source, _kind);
  if (_categories.contains(of)) {
    _sorting->clear();
    return;
  }
  _sorting->addInstead([self = QPointer(this), sources = server(), of,
                        source = _source.toStdString(),
                        kind = kindCalled(_kind)](std::stop_token stop) {
    std::string error;
    auto found = sources->categories(source, kind, stop, error);
    if (stop.stop_requested() || !error.empty())
      return;
    post(self, [found = std::move(found), of](PhOnlineAssetsModel &model) {
      model._categories[of] = found;
      emit model.categoriesChanged();
    });
  });
}

void PhOnlineAssetsModel::ask(size_t offset) {
  const uint64_t question = ++_question;
  PhOnlineAssetQuery query;
  query.words = _search.toStdString();
  query.kind = kindCalled(_kind);
  query.category = _category.toStdString();
  query.license = _license.toStdString();
  query.sort = sortCalled(_sort);
  query.offset = offset;
  query.withRestricted = withRestricted();
  setState(QStringLiteral("searching"));
  // Only the newest question matters.
  _asking->addInstead([self = QPointer(this), sources = server(),
                       source = _source.toStdString(), query,
                       question](std::stop_token stop) {
    std::string error;
    PhOnlineAssetPage page = sources->search(source, query, stop, error);
    if (stop.stop_requested())
      return;
    post(self, [page = std::move(page), offset = query.offset, question,
                error](PhOnlineAssetsModel &model) mutable {
      if (model._question != question)
        return;
      if (!error.empty()) {
        model.setState(QStringLiteral("failed"), fromText(error));
        return;
      }
      model.showPage(std::move(page), offset);
      model.setState(QStringLiteral("ready"));
    });
  });
}

void PhOnlineAssetsModel::showPage(PhOnlineAssetPage page, size_t offset) {
  const size_t before = offset == 0 ? 0 : _rows.size();
  if (offset == 0) {
    // The pictures of what is no longer shown are not waited for.
    for (const auto &line : _picturing)
      line->clear();
    beginResetModel();
    _rows.clear();
    for (PhOnlineAsset &asset : page.assets)
      _rows.push_back({std::move(asset), {}});
    endResetModel();
  } else if (!page.assets.empty()) {
    beginInsertRows({}, static_cast<int>(_rows.size()),
                    static_cast<int>(_rows.size() + page.assets.size()) - 1);
    for (PhOnlineAsset &asset : page.assets)
      _rows.push_back({std::move(asset), {}});
    endInsertRows();
  }
  // No more than there are, should a page come short.
  _isTotalKnown = page.total > 0 || page.next == 0;
  _total = page.assets.empty() || page.total == 0
               ? static_cast<int>(_rows.size())
               : static_cast<int>(page.total);
  _next = page.next > 0 ? page.next : _rows.size();

  for (size_t i = before; i < _rows.size(); ++i)
    _picturing[i % _picturing.size()]->add(
        [self = QPointer(this), sources = server(),
         source = _source.toStdString(), asset = _rows[i].asset,
         i](std::stop_token stop) {
          const std::string file = sources->picture(source, asset, stop);
          if (file.empty() || stop.stop_requested())
            return;
          post(self, [file, id = asset.id, i](PhOnlineAssetsModel &model) {
            if (i >= model._rows.size() || model._rows[i].asset.id != id)
              return;
            model._rows[i].picture =
                QUrl::fromLocalFile(fromText(file)).toString();
            const QModelIndex at = model.index(static_cast<int>(i));
            emit model.dataChanged(at, at, {PictureRole});
          });
        });
}

QVariantMap PhOnlineAssetsModel::chosen() const {
  if (!_chosen)
    return {};
  QVariantMap chosen = PhAssetOrigins::describe(_chosen->origin);
  chosen.insert(QStringLiteral("id"), fromText(_chosen->id));
  chosen.insert(QStringLiteral("name"), fromText(_chosen->name));
  chosen.insert(QStringLiteral("kind"), kindName(_chosen->kind));
  return chosen;
}

QVariantList PhOnlineAssetsModel::variants() const {
  const auto *brought = _chosen ? broughtOf(*_chosen) : nullptr;
  QVariantList all;
  for (const PhOnlineAssetVariant &variant : _variants)
    all << QVariantMap{
        {"name", fromText(variant.name)},
        {"bytes", static_cast<double>(variant.size())},
        {"isInProject", brought && brought->contains(variant.name)}};
  return all;
}

bool PhOnlineAssetsModel::isInProject() const {
  const auto *brought =
      _chosen && _variant >= 0 ? broughtOf(*_chosen) : nullptr;
  return brought &&
         brought->contains(_variants[static_cast<size_t>(_variant)].name);
}

void PhOnlineAssetsModel::choose(const QString &id) {
  const auto row = std::ranges::find(
      _rows, id.toStdString(), [](const Row &each) { return each.asset.id; });
  if (_chosen && row != _rows.end() && _chosen->id == row->asset.id &&
      !_variants.empty())
    return;
  _chosen = row == _rows.end() ? nullptr
                               : std::make_unique<PhOnlineAsset>(row->asset);
  _variants.clear();
  _variant = -1;
  _fetchError.clear();
  emit chosenChanged();
  emit fetchingChanged();
  if (!_chosen) {
    _choosing->clear();
    return;
  }
  _choosing->addInstead([self = QPointer(this), sources = server(),
                         source = _source.toStdString(),
                         asset = *_chosen](std::stop_token stop) {
    std::string error;
    auto found = sources->variants(source, asset, stop, error);
    if (stop.stop_requested())
      return;
    post(self, [found = std::move(found), id = asset.id,
                error](PhOnlineAssetsModel &model) mutable {
      if (!model._chosen || model._chosen->id != id)
        return;
      if (error.empty())
        return model.showVariants(std::move(found));
      model._fetchError = fromText(error);
      emit model.fetchingChanged();
    });
  });
}

void PhOnlineAssetsModel::showVariants(
    std::vector<PhOnlineAssetVariant> variants) {
  _variants = std::move(variants);
  auto same = std::ranges::find(_variants, _size, &PhOnlineAssetVariant::name);
  // In a size the project has it in, when that is another one: it is marked in
  // the list, and this is where it is found.
  const auto *brought = _chosen ? broughtOf(*_chosen) : nullptr;
  if (brought && !brought->contains(_size))
    if (const auto there = std::ranges::find_if(
            _variants,
            [&](const auto &each) { return brought->contains(each.name); });
        there != _variants.end())
      same = there;
  _variant = _variants.empty() ? -1
             : same == _variants.end()
                 ? 0
                 : static_cast<int>(same - _variants.begin());
  emit chosenChanged();
}

void PhOnlineAssetsModel::setVariant(int index) {
  if (index == _variant || index < 0 ||
      index >= static_cast<int>(_variants.size()))
    return;
  _variant = index;
  _size = _variants[static_cast<size_t>(index)].name;
  emit chosenChanged();
}

void PhOnlineAssetsModel::showInProject() {
  if (!server() || !_chosen || _variant < 0)
    return;
  if (const std::string there = server()->findBrought(
          *_chosen, _variants[static_cast<size_t>(_variant)]);
      !there.empty())
    emit shown(inProject(there));
}

void PhOnlineAssetsModel::addToProject() {
  // As it is now, should a change not be read yet.
  readProject();
  if (isInProject())
    return showInProject();
  auto *sources = server();
  const std::string root = projectRoot();
  if (!sources || !_chosen || _variant < 0 || !_fetching.isEmpty() ||
      root.empty())
    return;
  if (_chosen->origin.isRestricted() && !withRestricted())
    return;
  const PhOnlineAsset asset = *_chosen;
  const PhOnlineAssetVariant variant = _variants[static_cast<size_t>(_variant)];

  std::optional<double> scale;
  if (!_hasRealSizes && !autoScalesModels())
    scale = modelScale();
  const uint64_t fetch = ++_fetch;
  _fetching = fromText(asset.name);
  _progress = 0.0;
  _fetchError.clear();
  emit fetchingChanged();
  _stopFetching = std::stop_source();
  _downloading->add([self = QPointer(this), sources, root, fetch, asset,
                     variant, scale, source = _source.toStdString(),
                     mine = _stopFetching.get_token()](std::stop_token stop) {
    // Ended by the person, and by the editor closing.
    std::stop_source either;
    const auto ask = [&either] { either.request_stop(); };
    const std::stop_callback byPerson(mine, ask);
    const std::stop_callback byClosing(stop, ask);
    std::string error;
    int shown = -1;
    const auto download = sources->download(
        source, asset, variant, either.get_token(),
        [&](int64_t received, int64_t total) {
          const int percent =
              total > 0 ? static_cast<int>(received * 100 / total) : 0;
          if (percent == shown)
            return;
          shown = percent;
          post(self, [fetch, percent](PhOnlineAssetsModel &model) {
            if (model._fetch != fetch || model._fetching.isEmpty())
              return;
            model._progress = percent / 100.0;
            emit model.fetchingChanged();
          });
        },
        error);
    if (stop.stop_requested())
      return;
    post(self,
         [download, error, root, fetch, scale](PhOnlineAssetsModel &model) {
           // Cancelled, and said so already.
           if (model._fetch != fetch || model._fetching.isEmpty())
             return;
           if (!download)
             return model.endFetching(fromText(error));
           // It was for the project that was open.
           if (projectRoot() != root)
             return model.endFetching({});
           std::string why;
           const std::string path = server()->bring(*download, why, scale);
           model.endFetching(fromText(why));
           if (!path.empty())
             emit model.added(inProject(path));
         });
  });
}

void PhOnlineAssetsModel::cancelFetching() {
  if (_fetching.isEmpty())
    return;
  endFetching({});
  _stopFetching.request_stop();
}

void PhOnlineAssetsModel::endFetching(const QString &error) {
  if (!error.isEmpty())
    PH_LOG_ERROR("{}: {}", _fetching.toStdString(), error.toStdString());
  _fetching.clear();
  _progress = 0.0;
  _fetchError = error;
  emit fetchingChanged();
}

void PhOnlineAssetsModel::openLink(const QString &url) {
  PhAssetOrigins::openPage(url);
}
