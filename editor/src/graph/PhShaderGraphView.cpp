#include "graph/PhShaderGraphView.hpp"

#include "PhEditor.hpp"
#include "common/PhLiveImageProvider.hpp"
#include <PhEngine.hpp>
#include <core/PhImage.hpp>
#include <core/PhRef.hpp>
#include <resource/3d/PhGraphMaterial3dResource.hpp>
#include <resource/PhResourceServer.hpp>
#include <resource/graph/PhGeometryGraphResource.hpp>
#include <resource/graph/PhLayerShaderResource.hpp>
#include <resource/graph/PhParticleGraphResource.hpp>
#include <resource/graph/PhShaderGraphResource.hpp>
#include <scene/3d/PhMaterial3dPreview.hpp>
#include <scene/3d/PhScene3dPreview.hpp>
#include <scene/3d/components/PhGeometryGraphComponent3d.hpp>
#include <scene/composite/PhLayerShaderPreview.hpp>

namespace {
// Drawn at twice what the panel shows it at, for screens that dense.
constexpr int kBallSize = 320;
constexpr int kLayerWidth = 480;
// Between pictures of a graph that moves on its own.
constexpr qint64 kLiveEveryMs = 66;
// And of a geometry that is being worked on.
constexpr qint64 kGeometryEveryMs = 30;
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
  _geometryGraph = std::dynamic_pointer_cast<PhGeometryGraphResource>(_graph);
  _space.reset();
  _node.clear();
  _summary.clear();
  if (!_issues.empty()) {
    _issues.clear();
    emit issuesChanged();
  }
  emit changed();
}

void PhShaderGraphView::setNode(const std::string &nodeId) {
  if (nodeId == _node)
    return;
  _node = nodeId;
  if (_space && _space->geometry())
    _space->geometry()->look(_node);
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

  if (_geometryGraph &&
      PhGeometryGraphResource::hasGeometry(_geometryGraph->model()))
    return pollGeometry();
  if (_space && _space->geometry()) {
    // Its Geometry Output is gone: a solid's, or nothing.
    _space.reset();
    _drawn.reset();
    _summary.clear();
    _issues.clear();
    emit issuesChanged();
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
    if (_geometryGraph && !_space) {
      _space = std::make_unique<PhScene3dPreview>();
      _space->openSolid(_geometryGraph);
      _sinceOpened.start();
    }
    render();
  }
}

void PhShaderGraphView::pollGeometry() {
  if (!_space || !_space->geometry()) {
    _space = std::make_unique<PhScene3dPreview>();
    _space->openGeometry(_geometryGraph);
    _space->geometry()->look(_node);
    _sinceOpened.start();
    _drawn.reset();
  }
  auto &geometry = *_space->geometry();
  if (!geometry.hasLiveContent() ||
      (_sinceDrawn.isValid() && _sinceDrawn.elapsed() < kGeometryEveryMs))
    return;
  render();

  std::vector<PhShaderGraphIssue> issues;
  for (const auto &[id, report] : geometry.nodes())
    if (report.said.severity >= PhSeverity::Warning)
      issues.push_back({id, report.said.message});
  // One that has nothing wrong at a node has it as a whole.
  const PhDiagnostic status = geometry.status();
  const QString problem = issues.empty() && !geometry.isWorking() &&
                                  status.severity >= PhSeverity::Warning
                              ? QString::fromStdString(status.message)
                              : QString();
  QString summary;
  if (const auto shown = geometry.nodes().find(geometry.shownNode());
      shown != geometry.nodes().end()) {
    const auto &report = shown->second;
    summary = tr("%L1 points, %L2 faces").arg(report.points).arg(report.faces);
    if (report.copies > 0)
      summary += tr(", %L1 copies").arg(report.copies);
    summary += tr(", %1 ms").arg(report.milliseconds, 0, 'f', 1);
  }
  if (summary != _summary || problem != _problem) {
    _summary = summary;
    _problem = problem;
    emit changed();
  }
  if (issues != _issues) {
    _issues = std::move(issues);
    emit issuesChanged();
  }
}

void PhShaderGraphView::rotate(qreal dx, qreal dy) {
  if ((!_ball && !_space) || _source.isEmpty())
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
