#include "PhEditor.hpp"
#include "PhUserDialog.hpp"

#include <QAction>
#include <QColorDialog>
#include <QCursor>
#include <QFileDialog>
#include <QMenu>
#include <QMessageBox>
#include <QMetaObject>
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

QVariant PhEditor::pickColor(const QColor &initial, const QString &title) {
  const QColor color = QColorDialog::getColor(
      initial, hostWidget(), title.isEmpty() ? tr("Select Color") : title,
      QColorDialog::ShowAlphaChannel);
  return color.isValid() ? QVariant(color) : QVariant();
}

void PhEditor::showEditMenu(QObject *field) {
  if (!field)
    return;

  const bool hasSelection =
      !field->property("selectedText").toString().isEmpty();
  const bool readOnly = field->property("readOnly").toBool();
  const bool canPaste = field->property("canPaste").toBool();

  QMenu menu(hostWidget());

  QAction *cut = menu.addAction(tr("Cut"));
  cut->setEnabled(hasSelection && !readOnly);
  connect(cut, &QAction::triggered, field,
          [field] { QMetaObject::invokeMethod(field, "cut"); });

  QAction *copy = menu.addAction(tr("Copy"));
  copy->setEnabled(hasSelection);
  connect(copy, &QAction::triggered, field,
          [field] { QMetaObject::invokeMethod(field, "copy"); });

  QAction *paste = menu.addAction(tr("Paste"));
  paste->setEnabled(canPaste && !readOnly);
  connect(paste, &QAction::triggered, field,
          [field] { QMetaObject::invokeMethod(field, "paste"); });

  menu.addSeparator();
  QAction *selectAll = menu.addAction(tr("Select All"));
  connect(selectAll, &QAction::triggered, field,
          [field] { QMetaObject::invokeMethod(field, "selectAll"); });

  menu.exec(QCursor::pos());
}
