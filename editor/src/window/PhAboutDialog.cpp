#include "PhAboutDialog.hpp"
#include "PhEditor.hpp"

#include <PhVersion.hpp>
#include <QDialog>
#include <QPalette>
#include <QQmlContext>
#include <QQuickWidget>
#include <QUrl>
#include <QVBoxLayout>

QString PhAboutModel::name() const {
  return QString::fromStdString(PhVersion::name());
}

QString PhAboutModel::version() const {
  return QString::fromStdString(PhVersion::version());
}

QString PhAboutModel::commit() const {
  return QString::fromStdString(PhVersion::commit());
}

QString PhAboutModel::buildStamp() const {
  return QString::fromStdString(PhVersion::full());
}

void PhAboutModel::close() { emit closeRequested(); }

void phShowAboutDialog(QWidget *parent) {
  QDialog dialog(parent);
  dialog.setWindowTitle(
      QObject::tr("About %1").arg(QString::fromStdString(PhVersion::name())));
  dialog.setModal(true);

  auto *view = new QQuickWidget(&dialog);
  view->setResizeMode(QQuickWidget::SizeViewToRootObject);
  view->setClearColor(dialog.palette().color(QPalette::Window));

  // Parented to the view: the model has to outlive the QML that reads it (see
  // PhSettingsDialog for what happens when it does not).
  auto *model = new PhAboutModel(view);
  QObject::connect(model, &PhAboutModel::closeRequested, &dialog,
                   &QDialog::accept);

  auto *ctx = view->rootContext();
  ctx->setContextProperty("editor", &PhEditor::getInstance());
  ctx->setContextProperty("theme", PhEditor::getInstance().theme());
  ctx->setContextProperty("about", model);
  view->setSource(QUrl("qrc:/src/window/AboutDialog.qml"));

  auto *layout = new QVBoxLayout(&dialog);
  layout->setContentsMargins(0, 0, 0, 0);
  layout->addWidget(view);

  dialog.exec();
}
