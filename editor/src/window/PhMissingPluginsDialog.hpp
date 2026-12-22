#pragma once

#include <plugin/PhPluginCatalog.hpp>
#include <plugin/PhPluginServer.hpp>

#include <QDialog>
#include <thread>
#include <vector>

class QLabel;
class QProgressBar;
class QPushButton;

// What a project uses that cannot run on this machine, or is here in a version
// it does not take, asked about before it opens: what the release offers is
// installed from here, anything else from a .phplugin file. Opening it anyway
// stays possible -- its files are kept as they are -- but what needs the
// missing plugins will not be there.
class PhMissingPluginsDialog : public QDialog {
  Q_OBJECT

public:
  // True to go on opening `project` (its folder or phantom.toml): nothing is
  // missing, everything missing was installed, or the person chose to open it
  // anyway. Shows nothing when nothing is missing.
  static bool settle(QWidget *parent, const QString &project);

private:
  PhMissingPluginsDialog(QWidget *parent, QString project,
                         std::vector<PhMissingPlugin> missing);
  ~PhMissingPluginsDialog() override;

  // The list again, after an install; closes with "open" once it is empty.
  void refresh();
  void showList();
  void fetchCatalog();
  // What the release offers of the missing ones.
  std::vector<PhPluginOffer> installable() const;
  void installOffered();
  void installFile();
  void finishDownloads(const std::vector<std::string> &files,
                       const std::string &error);
  void setBusy(bool busy);
  // Tall enough for its wrapped lines at the width it has.
  void fitHeight();
  void resizeEvent(QResizeEvent *event) override;

  QString _project;
  std::vector<PhMissingPlugin> _missing;
  PhPluginCatalog _catalog;
  bool _catalogRead = false;
  QStringList _messages;

  QLabel *_list = nullptr;
  QLabel *_status = nullptr;
  QProgressBar *_progress = nullptr;
  QPushButton *_install = nullptr;
  QPushButton *_fromFile = nullptr;
  QPushButton *_open = nullptr;
  QPushButton *_cancel = nullptr;

  // Last: stopped and joined first, while what it posts back to still exists.
  std::jthread _worker;
};
