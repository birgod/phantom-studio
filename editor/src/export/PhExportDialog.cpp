#include "export/PhExportDialog.hpp"

#include "PhEditor.hpp"
#include "common/PhIconProvider.hpp"
#include "export/PhExportModel.hpp"
#include "theme/PhTheme.hpp"

#include <QQmlContext>
#include <QQmlEngine>
#include <QQuickWidget>
#include <QUrl>
#include <QVBoxLayout>
#include <utility>

PhExportDialog::PhExportDialog(QWidget *parent,
                               std::function<bool(const QString &)> start)
    : QDialog(parent), _start(std::move(start)) {
  setWindowTitle(tr("Export Project"));
  resize(500, 660);

  auto *view = new QQuickWidget(this);
  view->setResizeMode(QQuickWidget::SizeRootObjectToView);
  view->setClearColor(Qt::transparent);
  // Parented to the view, so as to outlive the QML that reads it.
  _model = new PhExportModel(view);
  connect(_model, &PhExportModel::startRequested, this, [this] {
    if (!_model->problem().isEmpty())
      return;
    _model->keep();
    if (_start(_model->folder()))
      hide();
  });
  connect(_model, &PhExportModel::closeRequested, this, &QDialog::hide);

  PhIconProvider::install(view->engine());
  auto *context = view->rootContext();
  context->setContextProperty("editor", &PhEditor::instance());
  context->setContextProperty("theme", PhEditor::instance().theme());
  context->setContextProperty("exporter", _model);
  view->setSource(QUrl("qrc:/src/export/ExportDialog.qml"));

  auto *layout = new QVBoxLayout(this);
  layout->setContentsMargins(0, 0, 0, 0);
  layout->addWidget(view);
}

void PhExportDialog::present(const QString &startFolder,
                             const QString &activeScene) {
  _model->prepare(startFolder, activeScene);
  show();
  raise();
  activateWindow();
}
