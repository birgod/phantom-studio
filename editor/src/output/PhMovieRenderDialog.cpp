#include "output/PhMovieRenderDialog.hpp"

#include "PhEditor.hpp"
#include "common/PhIconProvider.hpp"
#include "output/PhMovieRenderModel.hpp"
#include "theme/PhTheme.hpp"

#include <QFileInfo>
#include <QMessageBox>
#include <QQmlContext>
#include <QQuickWidget>
#include <QUrl>
#include <QVBoxLayout>
#include <utility>

PhMovieRenderDialog::PhMovieRenderDialog(QWidget *parent,
                                         std::function<bool()> settled)
    : QDialog(parent), _settled(std::move(settled)) {
  setWindowTitle(tr("Render Movie"));
  resize(480, 520);

  auto *view = new QQuickWidget(this);
  view->setResizeMode(QQuickWidget::SizeRootObjectToView);
  view->setClearColor(Qt::transparent);
  // Parented to the view, so as to outlive the QML that reads it.
  _model = new PhMovieRenderModel(view);
  connect(_model, &PhMovieRenderModel::startRequested, this,
          &PhMovieRenderDialog::start);
  connect(_model, &PhMovieRenderModel::closeRequested, this, &QDialog::hide);
  connect(_model, &PhMovieRenderModel::finished, this, [this] {
    if (isVisible())
      return;
    // Seen, without taking the keyboard from what is being typed.
    setAttribute(Qt::WA_ShowWithoutActivating, true);
    show();
    setAttribute(Qt::WA_ShowWithoutActivating, false);
  });

  PhIconProvider::install(view->engine());
  auto *context = view->rootContext();
  context->setContextProperty("editor", &PhEditor::instance());
  context->setContextProperty("theme", PhEditor::instance().theme());
  context->setContextProperty("render", _model);
  view->setSource(QUrl("qrc:/src/output/RenderDialog.qml"));

  auto *layout = new QVBoxLayout(this);
  layout->setContentsMargins(0, 0, 0, 0);
  layout->addWidget(view);
}

void PhMovieRenderDialog::present(const QString &sceneAsset) {
  if (!isVisible() && !_model->job().value("active").toBool())
    _model->prepare(sceneAsset);
  show();
  raise();
  activateWindow();
}

void PhMovieRenderDialog::start() {
  if (!_model->problem().isEmpty() || !_settled())
    return;
  if (const QString there = _model->fileInTheWay();
      !there.isEmpty() &&
      QMessageBox::question(this, windowTitle(),
                            tr("%1 is there already. Write over it?")
                                .arg(QFileInfo(there).fileName()),
                            QMessageBox::Yes | QMessageBox::Cancel,
                            QMessageBox::Cancel) != QMessageBox::Yes)
    return;
  _model->begin();
}
