#include "graph/PhShaderGraphView.hpp"

#include "PhEditor.hpp"
#include "common/PhLiveImageProvider.hpp"
#include <PhEngine.hpp>
#include <core/PhImage.hpp>
#include <core/PhRef.hpp>
#include <resource/3d/PhGraphMaterial3dResource.hpp>
#include <resource/PhResourceServer.hpp>
#include <resource/graph/PhLayerShaderResource.hpp>
#include <resource/graph/PhShaderGraphResource.hpp>
#include <scene/3d/PhMaterial3dPreview.hpp>
#include <scene/composite/PhLayerShaderPreview.hpp>

namespace {
// Drawn at twice what the panel shows it at, for screens that dense.
constexpr int kBallSize = 320;
constexpr int kLayerWidth = 480;
// Between pictures of a graph that moves on its own.
constexpr qint64 kLiveEveryMs = 66;
constexpr float kRadiansPerPixel = 0.01f;
} // namespace

PhShaderGraphView::PhShaderGraphView(QObject *parent)
    : QObject(parent), _key(QStringLiteral("shadergraph/%1")
                                .arg(reinterpret_cast<quintptr>(this))) {}

PhShaderGraphView::~PhShaderGraphView() {
  PhLiveImageProvider::unpublish(_key);
}

void PhShaderGraphView::setGraph(const std::string &assetId) {
  if (assetId == _assetId)
    return;
  _assetId = assetId;
  auto *resources = PhEditor::engine().findSubsystem<PhResourceServer>();
  _graph = resources && !assetId.empty()
               ? std::dynamic_pointer_cast<PhCompiledGraphResource>(
                     resources->findById(assetId))
               : nullptr;
  _drawn.reset();
  _source.clear();
  _problem.clear();
  PhLiveImageProvider::unpublish(_key);
  _material.reset();
  if (auto surface = std::dynamic_pointer_cast<PhShaderGraphResource>(_graph)) {
    _material = std::make_shared<PhGraphMaterial3dResource>();
    _material->setGraph(PhRef<PhShaderGraphResource>(std::move(surface)));
  } else {
    _ball.reset();
  }
  _layerShader = std::dynamic_pointer_cast<PhLayerShaderResource>(_graph);
  if (!_layerShader)
    _layer.reset();
  emit changed();
}

void PhShaderGraphView::poll() {
  if (!_graph)
    return;
  const PhDiagnostic status = _graph->status();
  QString problem;
  if (status.severity == PhSeverity::Error ||
      status.severity == PhSeverity::Warning)
    problem = QString::fromStdString(status.message);
  if (problem != _problem) {
    _problem = problem;
    emit changed();
  }

  const auto program = _graph->program();
  if (!program)
    return;
  if (program != _drawn ||
      (program->usesTime && _sinceDrawn.elapsed() >= kLiveEveryMs)) {
    _drawn = program;
    render();
  }
}

void PhShaderGraphView::rotate(qreal dx, qreal dy) {
  if (!_ball || !_drawn)
    return;
  _ball->rotate(static_cast<float>(dx) * kRadiansPerPixel,
                static_cast<float>(dy) * kRadiansPerPixel);
  render();
}

void PhShaderGraphView::render() {
  _sinceDrawn.start();
  std::shared_ptr<PhImage> frame;
  if (_material) {
    if (!_ball)
      _ball = std::make_unique<PhMaterial3dPreview>();
    frame = _ball->render(_material, kBallSize);
  } else if (_layerShader) {
    if (!_layer)
      _layer = std::make_unique<PhLayerShaderPreview>();
    frame = _layer->render(_layerShader, kLayerWidth);
  }
  if (!frame || frame->height() == 0)
    return;
  _aspect = static_cast<qreal>(frame->width()) / frame->height();
  PhLiveImageProvider::publish(_key, std::move(frame));
  _source = PhLiveImageProvider::urlFor(_key);
  emit changed();
}
