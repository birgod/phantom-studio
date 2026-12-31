#pragma once

#include "common/PhEditorApi.hpp"
#include <graph/PhShaderGraphCompiler.hpp>

#include <QElapsedTimer>
#include <QObject>
#include <QString>
#include <memory>
#include <string>
#include <vector>

class PhCompiledGraphResource;
class PhGraphMaterial3dResource;
class PhLayerShaderPreview;
class PhLayerShaderResource;
class PhMaterial3dPreview;
class PhParticleGraphResource;
class PhScene3dPreview;
class PhGeometryGraphResource;

// What the shader graph a canvas shows looks like as it is edited -- a material
// of it on a ball, a layer with it over a picture, particles that go by it, or
// the shape it is -- drawn again each time it compiles, and what is wrong with
// the graph as a whole when it does not. What is wrong at a node, the node
// says. Of a geometry graph it is what the selected node makes.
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
  // What is seen, in numbers: "Extrude: 24 points, 10 faces, 0.3 ms". Empty for
  // all but a geometry.
  Q_PROPERTY(QString summary READ summary NOTIFY changed)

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
  bool turns() const { return _material || _particleGraph || _geometryGraph; }
  const QString &problem() const { return _problem; }
  const QString &summary() const { return _summary; }

  // The node to show the geometry of; empty, or one that makes none, for what
  // the graph comes to.
  void setNode(const std::string &nodeId);
  // What is wrong with a geometry, at its nodes; that of a shader the graph
  // itself has (PhCompiledGraphResource::issues).
  const std::vector<PhShaderGraphIssue> &issues() const { return _issues; }

  // Turns it, by pixels dragged.
  Q_INVOKABLE void rotate(qreal dx, qreal dy);

signals:
  void changed();
  void issuesChanged();

private:
  void render();
  void pollGeometry();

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
  std::shared_ptr<PhGeometryGraphResource> _geometryGraph;
  std::unique_ptr<PhScene3dPreview> _space;
  QElapsedTimer _sinceOpened;
  // Of a geometry's: the node looked at, and what there is to say of it.
  std::string _node;
  QString _summary;
  std::vector<PhShaderGraphIssue> _issues;
  // The one drawn last.
  std::shared_ptr<const PhShaderGraphProgram> _drawn;
  QElapsedTimer _sinceDrawn;
  QString _key;
  QString _source;
  qreal _aspect = 1.0;
  QString _problem;
};
