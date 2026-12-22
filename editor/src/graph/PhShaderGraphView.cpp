#include "graph/PhShaderGraphView.hpp"

#include "PhEditor.hpp"
#include "common/PhLiveImageProvider.hpp"
#include <PhEngine.hpp>
#include <core/PhImage.hpp>
#include <core/PhRef.hpp>
#include <resource/3d/PhGraphMaterial3dResource.hpp>
#include <resource/PhResourceServer.hpp>
#include <resource/graph/PhShaderGraphResource.hpp>
#include <scene/3d/PhMaterial3dPreview.hpp>

namespace {
// Drawn at twice what the panel shows it at, for screens that dense.
constexpr int kSize = 320;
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
               ? std::dynamic_pointer_cast<PhShaderGraphResource>(
                     resources->findById(assetId))
               : nullptr;
  _drawn.reset();
  _source.clear();
  _problem.clear();
  PhLiveImageProvider::unpublish(_key);
  if (_graph) {
    _material = std::make_shared<PhGraphMaterial3dResource>();
    _material->setGraph(PhRef<PhShaderGraphResource>(_graph));
  } else {
    _material.reset();
    _preview.reset();
  }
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
  if (!_preview || !_drawn)
    return;
  _preview->rotate(static_cast<float>(dx) * kRadiansPerPixel,
                   static_cast<float>(dy) * kRadiansPerPixel);
  render();
}

void PhShaderGraphView::render() {
  _sinceDrawn.start();
  if (!_preview)
    _preview = std::make_unique<PhMaterial3dPreview>();
  auto frame = _preview->render(_material, kSize);
  if (!frame)
    return;
  PhLiveImageProvider::publish(_key, std::move(frame));
  _source = PhLiveImageProvider::urlFor(_key);
  emit changed();
}
