#include "PhEditor.hpp"
#include "PhUserDialog.hpp"

#include <QFileDialog>
#include <QMessageBox>
#include <QWidget>

PhEditor &PhEditor::getInstance() {
  static PhEditor editor;
  return editor;
}

QWidget *PhEditor::hostWidget() const {
  return _host ? _host->hostWindow() : nullptr;
}

void PhEditor::setHost(PhEditorHost *host) {
  _host = host;
  if (!_host)
    return;
  for (const auto &desc : _pendingPanels)
    _host->realizePanel(desc);
  _pendingPanels.clear();
}

void PhEditor::registerPanel(const PhPanelDescriptor &desc) {
  if (_host)
    _host->realizePanel(desc);
  else
    _pendingPanels.push_back(desc);
}

QVariantMap PhEditor::openDialog(const QString &qmlUrl, const QString &title,
                                 const QVariantMap &props) {
  return PhUserDialog::open(hostWidget(), qmlUrl, title, props);
}

QVariantMap PhEditor::openDialog(
    const QString &qmlUrl, const QString &title, const QVariantMap &props,
    const QList<QPair<QString, QObject *>> &objectProps) {
  return PhUserDialog::open(hostWidget(), qmlUrl, title, props, objectProps);
}

QString PhEditor::promptText(const QString &title, const QString &label,
                             const QString &initial) {
  const QVariantMap r =
      openDialog("qrc:/src/common/dialogs/NameInputForm.qml", title,
                 {{"label", label}, {"initialText", initial}});
  return r.value("name").toString();
}

bool PhEditor::confirm(const QString &title, const QString &message) {
  return QMessageBox::question(hostWidget(), title, message) ==
         QMessageBox::Yes;
}

QStringList PhEditor::openFiles(const QString &title, const QString &filter) {
  return QFileDialog::getOpenFileNames(hostWidget(), title, QString(), filter);
}
