#pragma once

#include "common/PhEditorApi.hpp"

#include <QElapsedTimer>
#include <QObject>
#include <QString>
#include <memory>
#include <string>

class PhCompiledGraphResource;
class PhGraphMaterial3dResource;
class PhLayerShaderPreview;
class PhLayerShaderResource;
class PhMaterial3dPreview;
class PhParticleGraphResource;
class PhScene3dPreview;
class PhSolidGraphResource;
struct PhShaderGraphProgram;

// What the shader graph a canvas shows looks like as it is edited -- a material
// of it on a ball, a layer with it over a picture, particles that go by it, or
// the solid it is -- drawn again each time it compiles, and what is wrong with
// the graph as a whole when it does not. What is wrong at a node, the node
// says.
class PH_EDITOR_API PhShaderGraphView : public QObject {
  Q_OBJECT
  // Whether the canvas shows a shader graph.
  Q_PROPERTY(bool available READ available NOTIFY changed)
  // The picture's URL; empty until there is one.
  Q_PROPERTY(QString source READ source NOTIFY changed)
  // How many times as wide as high it is.
  Q_PROPERTY(qreal aspect READ aspect NOTIFY changed)
  // Whether it can be turned: all but a layer.
  Q_PROPERTY(bool turns READ turns NOTIFY changed)
  // Empty while it compiles.
  Q_PROPERTY(QString problem READ problem NOTIFY changed)

public:
  explicit PhShaderGraphView(QObject *parent = nullptr);
  ~PhShaderGraphView() override;

  // The asset the canvas is open on; empty for a graph that is none, or is no
  // shader graph.
  void setGraph(const std::string &assetId);
  // Follows the graph: called every so often while the canvas is there.
  void poll();

  bool available() const { return _graph != nullptr; }
  const QString &source() const { return _source; }
  qreal aspect() const { return _aspect; }
  bool turns() const { return _material || _particleGraph || _solidGraph; }
  const QString &problem() const { return _problem; }

  // Turns it, by pixels dragged.
  Q_INVOKABLE void rotate(qreal dx, qreal dy);

signals:
  void changed();

private:
  void render();

  std::shared_ptr<PhCompiledGraphResource> _graph;
  std::string _assetId;
  // Of a surface's graph.
  std::shared_ptr<PhGraphMaterial3dResource> _material;
  std::unique_ptr<PhMaterial3dPreview> _ball;
  // Of a layer's.
  std::shared_ptr<PhLayerShaderResource> _layerShader;
  std::unique_ptr<PhLayerShaderPreview> _layer;
  // Of particles', or a solid's.
  std::shared_ptr<PhParticleGraphResource> _particleGraph;
  std::shared_ptr<PhSolidGraphResource> _solidGraph;
  std::unique_ptr<PhScene3dPreview> _space;
  QElapsedTimer _sinceOpened;
  // The one drawn last.
  std::shared_ptr<const PhShaderGraphProgram> _drawn;
  QElapsedTimer _sinceDrawn;
  QString _key;
  QString _source;
  qreal _aspect = 1.0;
  QString _problem;
};
