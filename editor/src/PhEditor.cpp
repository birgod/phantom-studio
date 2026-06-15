#include "PhEditor.hpp"
#include "PhUserDialog.hpp"

#include <PhFilePath.hpp>

#include <QAction>
#include <QColorDialog>
#include <QCursor>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMenu>
#include <QMessageBox>
#include <QMetaObject>
#include <QWidget>

PhEditor &PhEditor::getInstance() {
  static PhEditor editor;
  return editor;
}

// ── Drag & drop ─────────────────────────────────────────────────────────────
QString PhEditor::dragKey() const {
  return QStringLiteral("application/x-phantom-dragitem");
}

QString PhEditor::makeAssetDrag(const QString &filePath,
                                const QString &typeName) const {
  const int hash = filePath.indexOf('#');
  QJsonObject o;
  o["kind"] = "asset";
  o["typeName"] = typeName;
  o["path"] = hash >= 0 ? filePath.left(hash) : filePath;
  if (hash >= 0)
    o["fragment"] = filePath.mid(hash + 1);
  return QString::fromUtf8(QJsonDocument(o).toJson(QJsonDocument::Compact));
}

QString PhEditor::makeObjectDrag(const QString &objectId,
                                 const QString &typeName,
                                 const QString &sceneId,
                                 const QString &label) const {
  QJsonObject o;
  o["kind"] = "object";
  o["typeName"] = typeName;
  o["objectId"] = objectId;
  o["sceneId"] = sceneId;
  o["label"] = label;
  return QString::fromUtf8(QJsonDocument(o).toJson(QJsonDocument::Compact));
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

// Existing path (file pre-selected) or its directory, falling back to home.
static QString phPickPathStart(const QString &initial) {
  if (!initial.isEmpty()) {
    const QFileInfo info(QString::fromStdString(
        PhFilePath::resolveString(initial.toStdString())));
    if (info.exists())
      return info.filePath();
    if (info.dir().exists())
      return info.dir().path();
  }
  return QDir::homePath();
}

QString PhEditor::pickPath(const QString &mode, const QString &title,
                           const QString &filter, const QString &initial) {
  const QString start = phPickPathStart(initial);
  if (mode == "directory")
    return QFileDialog::getExistingDirectory(hostWidget(), title, start);
  if (mode == "save")
    return QFileDialog::getSaveFileName(hostWidget(), title, start, filter);
  return QFileDialog::getOpenFileName(hostWidget(), title, start, filter);
}

QVariant PhEditor::pickColor(const QColor &initial, const QString &title) {
  const QColor color = QColorDialog::getColor(
      initial, hostWidget(), title.isEmpty() ? tr("Select Color") : title,
      QColorDialog::ShowAlphaChannel);
  return color.isValid() ? QVariant(color) : QVariant();
}

int PhEditor::showChoiceMenu(const QStringList &options, int currentIndex) {
  QMenu menu(hostWidget());
  for (int i = 0; i < options.size(); ++i) {
    QAction *act = menu.addAction(options.at(i));
    act->setData(i);
    // Mark the current item in bold (a checkbox reads as a toggle, not a pick).
    if (i == currentIndex) {
      QFont font = act->font();
      font.setBold(true);
      act->setFont(font);
    }
  }
  QAction *chosen = menu.exec(QCursor::pos());
  return chosen ? chosen->data().toInt() : -1;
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
