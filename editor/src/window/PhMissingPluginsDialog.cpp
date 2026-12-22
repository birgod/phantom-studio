#include "window/PhMissingPluginsDialog.hpp"

#include "PhEditor.hpp"
#include <PhEngine.hpp>
#include <os/PhFilePath.hpp>
#include <plugin/PhPluginServer.hpp>

#include <QCoreApplication>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QPointer>
#include <QProgressBar>
#include <QPushButton>
#include <QResizeEvent>
#include <QVBoxLayout>
#include <algorithm>
#include <atomic>
#include <filesystem>
#include <memory>

namespace {

PhPluginServer *pluginServer() {
  return PhEditor::engine().findSubsystem<PhPluginServer>();
}

// Runs on the GUI thread, and only while `self` is alive.
template <typename F> void post(QPointer<PhMissingPluginsDialog> self, F f) {
  QMetaObject::invokeMethod(
      QCoreApplication::instance(),
      [self = std::move(self), f = std::move(f)]() mutable {
        if (self)
          f(*self);
      },
      Qt::QueuedConnection);
}

// Whether installing a copy is the answer.
bool isInstallable(const PhMissingPlugin &plugin) {
  return plugin.notInstalled || plugin.outdated;
}

QString megabytes(int64_t bytes) {
  return QString::number(static_cast<double>(bytes) / (1024.0 * 1024.0), 'f',
                         1) +
         QStringLiteral(" MB");
}

} // namespace

bool PhMissingPluginsDialog::settle(QWidget *parent, const QString &project) {
  auto *server = pluginServer();
  if (!server)
    return true;
  auto missing = server->missingFor(project.toStdString());
  if (missing.empty())
    return true;
  PhMissingPluginsDialog dialog(parent, project, std::move(missing));
  return dialog.exec() == QDialog::Accepted;
}

PhMissingPluginsDialog::PhMissingPluginsDialog(
    QWidget *parent, QString project, std::vector<PhMissingPlugin> missing)
    : QDialog(parent), _project(std::move(project)),
      _missing(std::move(missing)) {
  setWindowTitle(tr("Plugins This Project Uses"));
  setModal(true);
  setMinimumWidth(520);

  QString name = QFileInfo(_project).fileName();
  if (name == QStringLiteral("phantom.toml"))
    name = QFileInfo(QFileInfo(_project).absolutePath()).fileName();

  auto *layout = new QVBoxLayout(this);
  auto *intro = new QLabel(
      tr("<b>%1</b> uses plugins that this machine does not have, or not as "
         "the project needs them. What is made with them may be missing or "
         "not work until it does.")
          .arg(name.toHtmlEscaped()),
      this);
  intro->setWordWrap(true);
  layout->addWidget(intro);

  _list = new QLabel(this);
  _list->setWordWrap(true);
  _list->setTextFormat(Qt::RichText);
  layout->addWidget(_list);

  _status = new QLabel(this);
  _status->setWordWrap(true);
  layout->addWidget(_status);

  _progress = new QProgressBar(this);
  _progress->setVisible(false);
  layout->addWidget(_progress);

  auto *buttons = new QDialogButtonBox(this);
  _install =
      buttons->addButton(tr("Install and Open"), QDialogButtonBox::AcceptRole);
  _fromFile = buttons->addButton(tr("Install from File…"),
                                 QDialogButtonBox::ActionRole);
  _open = buttons->addButton(tr("Open Anyway"), QDialogButtonBox::ApplyRole);
  _cancel = buttons->addButton(QDialogButtonBox::Cancel);
  layout->addWidget(buttons);

  // Handled here rather than through the box's accepted(): installing is not
  // done until the downloads are.
  connect(_install, &QPushButton::clicked, this,
          &PhMissingPluginsDialog::installOffered);
  connect(_fromFile, &QPushButton::clicked, this,
          &PhMissingPluginsDialog::installFile);
  connect(_open, &QPushButton::clicked, this, &QDialog::accept);
  connect(_cancel, &QPushButton::clicked, this, [this] {
    _worker.request_stop();
    reject();
  });

  showList();
  fetchCatalog();
}

PhMissingPluginsDialog::~PhMissingPluginsDialog() { _worker.request_stop(); }

void PhMissingPluginsDialog::refresh() {
  if (auto *server = pluginServer())
    _missing = server->missingFor(_project.toStdString());
  if (_missing.empty()) {
    accept();
    return;
  }
  showList();
}

void PhMissingPluginsDialog::showList() {
  const auto offers = installable();
  QString html = QStringLiteral("<ul>");
  for (const PhMissingPlugin &plugin : _missing) {
    const auto offer = std::ranges::find(offers, plugin.id, &PhPluginOffer::id);
    const QString id = QString::fromStdString(plugin.id).toHtmlEscaped();
    QString line =
        QStringLiteral("<li><b>%1</b> — %2")
            .arg(offer != offers.end()
                     ? QString::fromStdString(offer->name).toHtmlEscaped()
                     : id,
                 QString::fromStdString(plugin.reason).toHtmlEscaped());
    if (!plugin.neededBy.empty()) {
      QStringList by;
      for (const auto &dependent : plugin.neededBy)
        by.append(QString::fromStdString(dependent).toHtmlEscaped());
      line += tr(" (needed by %1)").arg(by.join(QStringLiteral(", ")));
    }
    if (plugin.notInstalled && !plugin.range.empty())
      line += tr("; the project needs %1")
                  .arg(QString::fromStdString(plugin.range).toHtmlEscaped());
    if (offer != offers.end())
      line += tr("; the release offers %1 (%2)")
                  .arg(QString::fromStdString(offer->version).toHtmlEscaped(),
                       megabytes(offer->size));
    html += line + QStringLiteral("</li>");
  }
  html += QStringLiteral("</ul>");
  _list->setText(html);

  QStringList status = _messages;
  if (!_catalogRead && std::ranges::any_of(_missing, isInstallable))
    status.append(tr("Reading what the release offers…"));
  else if (_catalogRead && !_catalog.succeeded)
    status.append(QString::fromStdString(_catalog.message));
  else if (_catalogRead && !_catalog.sameBuild)
    status.append(QString::fromStdString(_catalog.message));
  _status->setText(status.join(QStringLiteral("\n")));
  _status->setVisible(!status.isEmpty());

  setBusy(false);
  fitHeight();
}

// A window keeps the height it was first shown at, and a wrapped label needs
// more of it the narrower it is and the more it says -- which changes once the
// dialog is up (what the release offers, a download's progress). Without this
// the last lines were cut off.
void PhMissingPluginsDialog::fitHeight() {
  QLayout *box = layout();
  box->activate();
  const int w =
      isVisible() ? width() : std::max(minimumWidth(), sizeHint().width());
  const int needed = box->hasHeightForWidth() ? box->totalHeightForWidth(w)
                                              : box->totalSizeHint().height();
  setMinimumHeight(needed);
  if (!isVisible())
    resize(w, needed);
}

void PhMissingPluginsDialog::resizeEvent(QResizeEvent *event) {
  QDialog::resizeEvent(event);
  // Wider needs fewer lines, narrower more.
  if (event->oldSize().width() != event->size().width())
    fitHeight();
}

void PhMissingPluginsDialog::fetchCatalog() {
  if (std::ranges::none_of(_missing, isInstallable)) {
    _catalogRead = true;
    showList();
    return;
  }
  _worker = std::jthread([self = QPointer(this)](std::stop_token stop) {
    PhPluginCatalog catalog = phFetchPluginCatalog({}, stop);
    if (stop.stop_requested())
      return;
    post(self, [catalog = std::move(catalog)](PhMissingPluginsDialog &dialog) {
      dialog._catalog = std::move(catalog);
      dialog._catalogRead = true;
      dialog.showList();
    });
  });
}

std::vector<PhPluginOffer> PhMissingPluginsDialog::installable() const {
  std::vector<PhPluginOffer> offers;
  if (!_catalog.succeeded || !_catalog.sameBuild)
    return offers;
  for (const PhMissingPlugin &plugin : _missing)
    if (isInstallable(plugin))
      if (const auto offer = std::ranges::find(_catalog.plugins, plugin.id,
                                               &PhPluginOffer::id);
          offer != _catalog.plugins.end() &&
          PhPluginManifest::satisfies(offer->version, plugin.range))
        offers.push_back(*offer);
  return offers;
}

void PhMissingPluginsDialog::setBusy(bool busy) {
  _install->setEnabled(!busy && !installable().empty());
  _fromFile->setEnabled(!busy);
  _open->setEnabled(!busy);
}

void PhMissingPluginsDialog::installOffered() {
  const auto offers = installable();
  if (offers.empty())
    return;
  setBusy(true);
  _messages.clear();
  _progress->setVisible(true);
  _progress->setRange(0, 0);
  fitHeight();

  _worker = std::jthread([self = QPointer(this), offers](std::stop_token stop) {
    std::vector<std::string> files;
    std::string failure;
    for (size_t i = 0; i < offers.size() && !stop.stop_requested(); ++i) {
      const PhPluginOffer &offer = offers[i];
      post(self, [i, count = offers.size(),
                  name = offer.name](PhMissingPluginsDialog &dialog) {
        dialog._status->setText(tr("Downloading %1 (%2 of %3)…")
                                    .arg(QString::fromStdString(name))
                                    .arg(i + 1)
                                    .arg(count));
        dialog._status->setVisible(true);
        dialog.fitHeight();
      });
      // Progress arrives far more often than it can be drawn.
      auto lastPercent = std::make_shared<std::atomic<int>>(-1);
      std::string error;
      const auto file = phDownloadPluginOffer(
          offer, PhFilePath::resolve("cache://plugins/downloads"), error,
          [self, lastPercent](int64_t received, int64_t total) {
            const int percent =
                total > 0 ? static_cast<int>(received * 100 / total) : -1;
            if (lastPercent->exchange(percent) != percent)
              post(self, [percent](PhMissingPluginsDialog &dialog) {
                if (percent < 0)
                  dialog._progress->setRange(0, 0);
                else {
                  dialog._progress->setRange(0, 100);
                  dialog._progress->setValue(percent);
                }
              });
            return true;
          },
          stop);
      if (file.empty()) {
        failure = offer.name + ": " + error;
        break;
      }
      files.push_back(PhFilePath::toUtf8(file));
    }
    if (stop.stop_requested())
      return;
    post(self, [files, failure](PhMissingPluginsDialog &dialog) {
      dialog.finishDownloads(files, failure);
    });
  });
}

// Installed here, on the GUI thread: installing loads into the running
// engine.
void PhMissingPluginsDialog::finishDownloads(
    const std::vector<std::string> &files, const std::string &error) {
  _progress->setVisible(false);
  _messages.clear();
  if (!error.empty())
    _messages.append(QString::fromStdString(error));
  if (auto *server = pluginServer())
    for (const auto &file : files) {
      const PhPluginInstall result = server->install(file);
      if (!result.succeeded)
        _messages.append(QString::fromStdString(result.message));
      std::error_code ignored;
      std::filesystem::remove(PhFilePath::fromUtf8(file), ignored);
    }
  refresh();
}

void PhMissingPluginsDialog::installFile() {
  const QString path = QFileDialog::getOpenFileName(
      this, tr("Install Plugin"), {}, tr("Plugins (*.phplugin)"));
  if (path.isEmpty())
    return;
  _messages.clear();
  if (auto *server = pluginServer()) {
    const PhPluginInstall result = server->install(path.toStdString());
    if (!result.succeeded)
      _messages.append(QString::fromStdString(result.message));
  }
  refresh();
}
