#include "export/PhExportModel.hpp"

#include "PhEditor.hpp"
#include <PhEngine.hpp>
#include <os/PhFilePath.hpp>
#include <settings/PhSettingsServer.hpp>
#include <PhProject.hpp>

#include <QDir>
#include <QFileInfo>

namespace {

// Whether an export may be written here: into an empty folder or a new one, or
// over an earlier export.
bool isFree(const QString &folder) {
  const QDir dir(folder);
  return !dir.exists() || dir.isEmpty() || dir.exists("export.toml") ||
         dir.exists(PhExportedApp::kFile);
}

} // namespace

PhExportModel::PhExportModel(QObject *parent) : QObject(parent) {}

PhExportSettings *PhExportModel::settings() const {
  return PhSettingsServer::section<PhExportSettings>();
}

void PhExportModel::prepare(const QString &startFolder) {
  const PhProject *project = PhEditor::engine().project();
  const QString root =
      project ? QString::fromStdString(project->root()) : QString();
  if (root != _project) {
    _project = root;
    _chosen.clear();
  }
  _parent = startFolder;
  settle();
}

bool PhExportModel::application() const {
  return settings() && settings()->form == PhExportForm::Application;
}

QString PhExportModel::name() const {
  if (settings() && !settings()->name.empty())
    return QString::fromStdString(settings()->name);
  const PhProject *project = PhEditor::engine().project();
  return project ? QString::fromStdString(project->name()) : QString();
}

QString PhExportModel::company() const {
  return settings() ? QString::fromStdString(settings()->company) : QString();
}

QString PhExportModel::version() const {
  return settings() ? QString::fromStdString(settings()->version) : QString();
}

QString PhExportModel::icon() const {
  return settings() ? QString::fromStdString(settings()->icon) : QString();
}

bool PhExportModel::carriesOutputs() const {
  return settings() && settings()->carriesOutputs;
}

bool PhExportModel::packs() const { return settings() && settings()->packs; }

int PhExportModel::encryption() const {
  return static_cast<int>(settings() ? settings()->encryption
                                     : PhExportEncryption::None);
}

bool PhExportModel::compressTextures() const {
  return settings() && settings()->compressTextures;
}

bool PhExportModel::siteSetup() const {
  return settings() && settings()->siteSetup;
}

bool PhExportModel::remoteManagement() const {
  return settings() && settings()->remoteManagement;
}

bool PhExportModel::isWindows() const {
#ifdef Q_OS_WIN
  return true;
#else
  return false;
#endif
}

bool PhExportModel::installer() const {
  return settings() && settings()->installer;
}

bool PhExportModel::isSigned() const {
  return settings() && settings()->isSigned;
}

QString PhExportModel::folder() const {
  if (!_chosen.isEmpty())
    return _chosen;
  // A name no folder takes is said to be one; the folder waits for a better.
  const bool nameFits =
      PhExportedApp::problemWithName(name().toStdString()).empty();
  const QString called = nameFits ? name() : tr("Export");
  return QDir(_parent).filePath(application() ? called
                                              : tr("%1 Runtime").arg(called));
}

void PhExportModel::settle() {
  _problem.clear();
  if (application()) {
    std::string why = PhExportedApp::problemWithName(name().toStdString());
    if (why.empty() && !company().isEmpty())
      why = PhExportedApp::problemWithName(company().toStdString());
    _problem = QString::fromStdString(why);
  }
  if (_problem.isEmpty() && !isFree(folder()))
    _problem = tr("%1 holds something else. Choose an empty folder.")
                   .arg(QDir::toNativeSeparators(folder()));
  emit changed();
}

void PhExportModel::setApplication(bool application) {
  if (settings())
    settings()->form =
        application ? PhExportForm::Application : PhExportForm::Folder;
  settle();
}

void PhExportModel::setName(const QString &name) {
  const PhProject *project = PhEditor::engine().project();
  const std::string given = name.trimmed().toStdString();
  // The project's own stays the project's, also when that is renamed.
  if (settings())
    settings()->name =
        project && given == project->name() ? std::string() : given;
  settle();
}

void PhExportModel::setCompany(const QString &company) {
  if (settings())
    settings()->company = company.trimmed().toStdString();
  settle();
}

void PhExportModel::setVersion(const QString &version) {
  if (settings())
    settings()->version = version.trimmed().toStdString();
  settle();
}

void PhExportModel::setIcon(const QString &file) {
  // By the project where it is in it, so that it is found on any machine.
  if (settings())
    settings()->icon = PhFilePath::shorten(file.trimmed().toStdString());
  settle();
}

void PhExportModel::setCarriesOutputs(bool carries) {
  if (settings())
    settings()->carriesOutputs = carries;
  settle();
}

void PhExportModel::setPacks(bool packs) {
  if (settings())
    settings()->packs = packs;
  settle();
}

void PhExportModel::setEncryption(int encryption) {
  if (settings())
    settings()->encryption = static_cast<PhExportEncryption>(encryption);
  settle();
}

void PhExportModel::setCompressTextures(bool compress) {
  if (settings())
    settings()->compressTextures = compress;
  settle();
}

void PhExportModel::setSiteSetup(bool allowed) {
  if (settings())
    settings()->siteSetup = allowed;
  settle();
}

void PhExportModel::setRemoteManagement(bool allowed) {
  if (settings())
    settings()->remoteManagement = allowed;
  settle();
}

void PhExportModel::setInstaller(bool makes) {
  if (settings())
    settings()->installer = makes;
  settle();
}

void PhExportModel::setSigned(bool isSigned) {
  if (settings())
    settings()->isSigned = isSigned;
  settle();
}

void PhExportModel::setFolder(const QString &folder) {
  const QString given = QDir::fromNativeSeparators(folder.trimmed());
  if (given.isEmpty() || QDir::isRelativePath(given)) {
    _chosen.clear();
  } else if (isFree(given)) {
    _chosen = QDir::cleanPath(given);
  } else {
    _parent = QDir::cleanPath(given);
    _chosen.clear();
  }
  settle();
}

void PhExportModel::keep() {
  auto &server = PhEditor::engine().getSubsystem<PhSettingsServer>();
  server.notifyChanged(PhTypeRegistry::getType<PhExportSettings>(), {});
  server.saveScope(PhSettingsScope::Project);
}
