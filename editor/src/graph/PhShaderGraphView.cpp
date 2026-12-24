#include "graph/PhShaderGraphView.hpp"

#include "PhEditor.hpp"
#include "common/PhLiveImageProvider.hpp"
#include <PhEngine.hpp>
#include <core/PhImage.hpp>
#include <core/PhRef.hpp>
#include <resource/3d/PhGraphMaterial3dResource.hpp>
#include <resource/PhResourceServer.hpp>
#include <resource/graph/PhLayerShaderResource.hpp>
#include <resource/graph/PhParticleGraphResource.hpp>
#include <resource/graph/PhShaderGraphResource.hpp>
#include <resource/graph/PhSolidGraphResource.hpp>
#include <scene/3d/PhMaterial3dPreview.hpp>
#include <scene/3d/PhScene3dPreview.hpp>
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
  _particleGraph = std::dynamic_pointer_cast<PhParticleGraphResource>(_graph);
  _solidGraph = std::dynamic_pointer_cast<PhSolidGraphResource>(_graph);
  _space.reset();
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
  const bool another = program != _drawn;
  if (another || ((program->usesTime || _particleGraph) &&
                  _sinceDrawn.elapsed() >= kLiveEveryMs)) {
    _drawn = program;
    // They may go somewhere else now: found again where they are.
    if (another && _particleGraph) {
      if (!_space)
        _space = std::make_unique<PhScene3dPreview>();
      _space->openParticleGraph(_particleGraph);
      _sinceOpened.start();
    }
    // The one that is there shows the new shader, seen from where it was.
    if (_solidGraph && !_space) {
      _space = std::make_unique<PhScene3dPreview>();
      _space->openSolid(_solidGraph);
      _sinceOpened.start();
    }
    render();
  }
}

void PhShaderGraphView::rotate(qreal dx, qreal dy) {
  if ((!_ball && !_space) || !_drawn)
    return;
  const float yaw = static_cast<float>(dx) * kRadiansPerPixel;
  const float pitch = static_cast<float>(dy) * kRadiansPerPixel;
  if (_ball)
    _ball->rotate(yaw, pitch);
  else
    _space->rotate(yaw, pitch);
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
  } else if (_space) {
    _space->setTime(_space->stillTime() +
                    double(_sinceOpened.elapsed()) * 1e-3);
    frame = _space->render(kBallSize);
  }
  if (!frame || frame->height() == 0)
    return;
  _aspect = static_cast<qreal>(frame->width()) / frame->height();
  PhLiveImageProvider::publish(_key, std::move(frame));
  _source = PhLiveImageProvider::urlFor(_key);
  emit changed();
}
