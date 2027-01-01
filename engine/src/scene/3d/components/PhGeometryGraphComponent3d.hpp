#pragma once

#include "core/PhRef.hpp"
#include "graph/PhGeometryMaker.hpp"
#include "reflection/PhApi.hpp"
#include "reflection/PhVariant.hpp"
#include "scene/3d/components/PhMeshModifierComponents3d.hpp"

#include <map>
#include <memory>
#include <string>

class PhGeometryGraphResource;

// Shows the geometry of a geometry graph as the mesh of its node, or makes
// something else of the mesh there is, where the graph has a Mesh Input. Among
// others that change the mesh it takes its turn as they do. What the graph
// breaks into pieces can be moved piece by piece (Mesh Copies).
//
// It is worked out on a thread of its own: until it is there what there was
// before is drawn, and no frame waits for it but those of a movie.
class PH_API PhGeometryGraphComponent3d : public PhMeshModifierComponent3d {
public:
  PhGeometryGraphComponent3d();
  ~PhGeometryGraphComponent3d() override;

  PhRef<PhGeometryGraphResource> graph() const;
  void setGraph(PhRef<PhGeometryGraphResource> graph);

  // By the names the graph's Graph Input declares; one left out is as declared
  // there.
  const PhVariant &values() const;
  void setValues(const PhVariant &values);
  // No value is the graph's own again.
  void setValue(const std::string &name, const PhVariant &value);
  // What there is to set (PhGeometryGraphResource::declared).
  PhVariant parameters() const;

  // Whether what is drawn is not of the settings and the graph there are yet.
  bool isWorking() const;

  // For the graph's own editor: shows what one of its nodes makes, by its id,
  // points too. Empty is what the graph comes to.
  void look(const std::string &node);
  // Of what is drawn: how each node did, and which of them it is of.
  const std::map<std::string, PhGeometryMaker::Report> &nodes() const;
  const std::string &shownNode() const;

  bool hasLiveContent() const override;

protected:
  void onUnload() override;
  Mesh modify(const Mesh &mesh) override;
  bool lookAround() override;
  bool waitForFirst() override;
  bool needsMesh() const override { return false; }
  bool takesMesh() const override;
  // By the number of their `piece`, as a Fracture or a Text gives them.
  bool takesApart() const override;
  std::shared_ptr<const Pieces> pieces() override;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
