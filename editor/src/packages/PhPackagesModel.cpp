#include "packages/PhPackagesModel.hpp"

#include "PhEditor.hpp"
#include "PhEngine.hpp"
#include "reflection/PhReflection.hpp"
#include "scripting/PhScriptPackageServer.hpp"
#include "scripting/PhScriptingServer.hpp"
#include "settings/PhEditorUiState.hpp"
#include "settings/PhSettingsServer.hpp"
#include "PhProject.hpp"

#include <QCoreApplication>
#include <QPointer>
#include <algorithm>
#include <cctype>
#include <string>

namespace {

PhScriptPackageServer *server() {
  return PhEditor::engine().findSubsystem<PhScriptPackageServer>();
}

std::string projectRoot() {
  const PhProject *project = PhEditor::engine().getProject();
  return project ? project->getRoot() : std::string();
}

// Runs on the GUI thread, and only while `self` is alive.
template <typename F> void post(QPointer<PhPackagesModel> self, F f) {
  QMetaObject::invokeMethod(
      QCoreApplication::instance(),
      [self = std::move(self), f = std::move(f)]() mutable {
        if (self)
          f(*self);
      },
      Qt::QueuedConnection);
}

QString stateName(PhScriptPackageState state) {
  switch (state) {
  case PhScriptPackageState::Ready:
    return QStringLiteral("Ready");
  case PhScriptPackageState::Resolving:
    return QStringLiteral("Resolving");
  case PhScriptPackageState::Installing:
    return QStringLiteral("Installing");
  case PhScriptPackageState::Failed:
    return QStringLiteral("Failed");
  case PhScriptPackageState::RestartNeeded:
    return QStringLiteral("RestartNeeded");
  case PhScriptPackageState::WaitingForApproval:
    return QStringLiteral("WaitingForApproval");
  }
  return {};
}

QString severityName(PhSeverity severity) {
  switch (severity) {
  case PhSeverity::Ok:
    return QStringLiteral("Ok");
  case PhSeverity::Info:
    return QStringLiteral("Info");
  case PhSeverity::Warning:
    return QStringLiteral("Warning");
  case PhSeverity::Error:
    return QStringLiteral("Error");
  }
  return {};
}

// Package names compare the way the language's index does: case never
// matters, and for PyPI neither do "-", "_" and "." (PEP 503).
std::string normalized(std::string name, const QString &language) {
  const bool python = language == QStringLiteral("python");
  for (char &c : name) {
    c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (python && (c == '_' || c == '.'))
      c = '-';
  }
  return name;
}

} // namespace

PhPackagesModel::PhPackagesModel(QObject *parent) : QObject(parent) {
  auto *packages = server();
  if (!packages)
    return;
  // Set before any project opens: the first job of one must already wait.
  packages->setApprovalRequired(true);
  // Told on the main thread, which is this one.
  _packagesConnection =
      packages->changed().connect([self = QPointer(this)](const auto &) {
        if (self) {
          self->approveIfRemembered();
          self->refresh();
        }
      });
  if (auto *settings = PhEditor::engine().findSubsystem<PhSettingsServer>())
    _settingsConnection =
        settings->changed().connect([self = QPointer(this)](const auto &) {
          if (self)
            self->refresh();
        });
  refresh();
}

PhPackagesModel::~PhPackagesModel() {
  if (auto *packages = server())
    packages->changed().disconnect(_packagesConnection);
  if (auto *settings = PhEditor::engine().findSubsystem<PhSettingsServer>())
    settings->changed().disconnect(_settingsConnection);
}

void PhPackagesModel::refresh() {
  const QStringList all = languages();
  if (!all.contains(_language))
    _language = all.isEmpty() ? QString() : all.first();
  emit changed();
}

QStringList PhPackagesModel::languages() const {
  QStringList out;
  if (auto *packages = server())
    for (const auto &language : packages->languages())
      out << QString::fromStdString(language);
  return out;
}

QStringList PhPackagesModel::languageLabels() const {
  auto *scripting = PhEditor::engine().findSubsystem<PhScriptingServer>();
  const auto infos = scripting ? scripting->getRegisteredLanguageInfos()
                               : std::vector<PhScriptLanguageInfo>{};
  QStringList out;
  for (const QString &language : languages()) {
    const auto it = std::ranges::find(infos, language.toStdString(),
                                      &PhScriptLanguageInfo::name);
    out << (it == infos.end() || it->displayName.empty()
                ? language
                : QString::fromStdString(it->displayName));
  }
  return out;
}

void PhPackagesModel::setLanguage(const QString &language) {
  if (_language == language)
    return;
  _language = language;
  _lookupName.clear();
  _versions.clear();
  _lookupState.clear();
  emit lookupChanged();
  emit changed();
}

QVariantList PhPackagesModel::packages() const {
  QVariantList out;
  auto *packages = server();
  if (!packages || _language.isEmpty())
    return out;
  const std::string language = _language.toStdString();
  const auto locked = packages->status(language).locked;
  for (const auto &package : packages->packages(language)) {
    const auto it =
        std::ranges::find(locked, normalized(package.name, _language),
                          [this](const PhScriptPackageVersion &v) {
                            return normalized(v.name, _language);
                          });
    QStringList features;
    for (const auto &feature : package.features)
      features << QString::fromStdString(feature);
    out << QVariantMap{{"name", QString::fromStdString(package.name)},
                       {"version", QString::fromStdString(package.version)},
                       {"features", features},
                       {"source", QString::fromStdString(package.source)},
                       {"locked", it == locked.end()
                                      ? QString()
                                      : QString::fromStdString(it->version)}};
  }
  return out;
}

QVariantList PhPackagesModel::dependencies() const {
  QVariantList out;
  auto *packages = server();
  if (!packages || _language.isEmpty())
    return out;
  const std::string language = _language.toStdString();
  const auto listed = packages->packages(language);
  for (const auto &version : packages->status(language).locked) {
    const bool isListed =
        std::ranges::any_of(listed, [&](const PhScriptPackage &p) {
          return normalized(p.name, _language) ==
                 normalized(version.name, _language);
        });
    if (!isListed)
      out << QVariantMap{{"name", QString::fromStdString(version.name)},
                         {"version", QString::fromStdString(version.version)}};
  }
  return out;
}

QString PhPackagesModel::state() const {
  auto *packages = server();
  return packages && !_language.isEmpty()
             ? stateName(packages->status(_language.toStdString()).state)
             : QString();
}

QString PhPackagesModel::message() const {
  auto *packages = server();
  return packages && !_language.isEmpty()
             ? QString::fromStdString(
                   packages->status(_language.toStdString()).diagnostic.message)
             : QString();
}

QString PhPackagesModel::severity() const {
  auto *packages = server();
  return packages && !_language.isEmpty()
             ? severityName(packages->status(_language.toStdString())
                                .diagnostic.severity)
             : QString();
}

QString PhPackagesModel::output() const {
  auto *packages = server();
  return packages && !_language.isEmpty()
             ? QString::fromStdString(
                   packages->status(_language.toStdString()).output)
             : QString();
}

bool PhPackagesModel::projectOpen() const { return !projectRoot().empty(); }

bool PhPackagesModel::add(const QString &name, const QString &version) {
  auto *packages = server();
  if (!packages || _language.isEmpty() || name.trimmed().isEmpty())
    return false;
  approve();
  return packages->add(_language.toStdString(), name.trimmed().toStdString(),
                       version.trimmed().toStdString());
}

bool PhPackagesModel::remove(const QString &name) {
  auto *packages = server();
  return packages && !_language.isEmpty() &&
         packages->remove(_language.toStdString(), name.toStdString());
}

void PhPackagesModel::update() {
  auto *packages = server();
  if (!packages || _language.isEmpty())
    return;
  approve();
  packages->update(_language.toStdString());
}

void PhPackagesModel::approve() {
  auto *packages = server();
  if (!packages || !projectOpen())
    return;
  if (!packages->approved()) {
    packages->approve();
    remember();
  }
}

void PhPackagesModel::approveIfRemembered() {
  auto *packages = server();
  const std::string root = projectRoot();
  if (!packages || root.empty() || packages->approved())
    return;
  const auto *ui = PhSettingsServer::section<PhEditorUiState>();
  if (ui && std::ranges::find(ui->packageApprovedProjects, root) !=
                ui->packageApprovedProjects.end())
    packages->approve();
}

void PhPackagesModel::remember() {
  const std::string root = projectRoot();
  auto *ui = PhSettingsServer::section<PhEditorUiState>();
  if (!ui || root.empty() ||
      std::ranges::find(ui->packageApprovedProjects, root) !=
          ui->packageApprovedProjects.end())
    return;
  ui->packageApprovedProjects.push_back(root);
  if (auto *settings = PhEditor::engine().findSubsystem<PhSettingsServer>())
    settings->saveScope(PhSettingsScope::User);
}

void PhPackagesModel::lookUp(const QString &name) {
  const QString trimmed = name.trimmed();
  if (trimmed.isEmpty() || _language.isEmpty())
    return;
  _lookupName = trimmed;
  _versions.clear();
  _lookupState = QStringLiteral("loading");
  emit lookupChanged();

  _lookupWorker =
      std::jthread([self = QPointer(this), language = _language.toStdString(),
                    wanted = trimmed.toStdString()](std::stop_token stop) {
        auto *packages = server();
        const auto found = packages ? packages->versions(language, wanted)
                                    : std::vector<std::string>{};
        if (stop.stop_requested())
          return;
        post(self, [found, wanted](PhPackagesModel &model) {
          // A lookup overtaken by another one says nothing.
          if (model._lookupName.toStdString() != wanted)
            return;
          model._versions.clear();
          for (const auto &version : found)
            model._versions << QString::fromStdString(version);
          model._lookupState = found.empty() ? QStringLiteral("failed")
                                             : QStringLiteral("ready");
          emit model.lookupChanged();
        });
      });
}
