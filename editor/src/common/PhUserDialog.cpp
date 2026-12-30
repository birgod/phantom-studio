#include "common/PhUserDialog.hpp"

#include "PhEditor.hpp"
#include "common/PhIconProvider.hpp"

#include <QDialog>
#include <QDialogButtonBox>
#include <QQmlContext>
#include <QQuickItem>
#include <QQuickWidget>
#include <QScreen>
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
  // Transparent and composited over the dialog, so the QML form sits on the
  // dialog's own background instead of the QQuickWidget's default opaque white.
  // Not the dialog's colour as the clear colour: a form need not paint a
  // background, and Qt's Direct3D 12 backend bakes transparent into the target,
  // so any other clear is one the debug layer warns about on every frame.
  qw->setAttribute(Qt::WA_AlwaysStackOnTop);
  qw->setClearColor(Qt::transparent);

  PhIconProvider::install(qw->engine());

  auto *ctx = qw->rootContext();
  ctx->setContextProperty("dialog", &dialog);
  ctx->setContextProperty("editor", &PhEditor::instance());
  ctx->setContextProperty("theme", PhEditor::instance().theme());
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

  // As large as the form is where there is room. Left to itself, Qt takes no
  // more than two thirds of the screen, and what is below was cut off. From
  // here on the form is as large as it is given room.
  dialog.resize(
      dialog.sizeHint().boundedTo(dialog.screen()->availableSize() * 0.9));
  qw->setResizeMode(QQuickWidget::SizeRootObjectToView);

  QVariantMap result;
  if (dialog.exec() == QDialog::Accepted) {
    if (auto *root = qw->rootObject())
      result = root->property("result").toMap();
  }
  return result;
}

} // namespace PhUserDialog
