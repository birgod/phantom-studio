#include "PhUserDialog.hpp"
#include "PhEditor.hpp"
#include "PhIconProvider.hpp"

#include <QDialog>
#include <QDialogButtonBox>
#include <QPalette>
#include <QQmlContext>
#include <QQuickItem>
#include <QQuickWidget>
#include <QUrl>
#include <QVBoxLayout>

namespace PhUserDialog {

QVariantMap open(QWidget *parent, const QString &qmlUrl, const QString &title,
                 const QVariantMap &props,
                 const QList<QPair<QString, QObject *>> &objectProps) {
  QDialog dialog(parent);
  dialog.setWindowTitle(title);
  dialog.setModal(true);

  auto *qw = new QQuickWidget(&dialog);
  qw->setResizeMode(QQuickWidget::SizeViewToRootObject);
  // Match the dialog's background so the QML form blends in instead of
  // rendering on the QQuickWidget's default opaque white.
  qw->setClearColor(dialog.palette().color(QPalette::Window));

  PhIconProvider::install(qw->engine());

  auto *ctx = qw->rootContext();
  ctx->setContextProperty("dialog", &dialog);
  ctx->setContextProperty("editor", &PhEditor::getInstance());
  ctx->setContextProperty("theme", PhEditor::getInstance().theme());
  for (auto it = props.begin(); it != props.end(); ++it)
    ctx->setContextProperty(it.key(), it.value());
  for (const auto &[key, obj] : objectProps)
    ctx->setContextProperty(key, obj);
  qw->setSource(QUrl(qmlUrl));

  auto *buttons = new QDialogButtonBox(
      QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
  QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog,
                   &QDialog::accept);
  QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog,
                   &QDialog::reject);

  auto *layout = new QVBoxLayout(&dialog);
  layout->addWidget(qw);
  layout->addWidget(buttons);

  QVariantMap result;
  if (dialog.exec() == QDialog::Accepted) {
    if (auto *root = qw->rootObject())
      result = root->property("result").toMap();
  }
  return result;
}

} // namespace PhUserDialog
