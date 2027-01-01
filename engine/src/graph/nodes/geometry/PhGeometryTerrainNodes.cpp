#include "graph/nodes/geometry/PhGeometryTerrainNodes.hpp"

#include "core/PhGeometryModify.hpp"
#include "core/PhImage.hpp"
#include "graph/PhGraphMeta.hpp"
#include "graph/PhGraphPort.hpp"
#include "reflection/PhReflection.hpp"
#include "render/PhHeightField.hpp"
#include "resource/texture/PhTextureResource.hpp"

#include <cmath>
#include <format>

namespace {

using Part = PhGeometryPart;

// What it is as ground, or an error that says why not.
std::optional<PhTerrain::Ground> groundOf(const PhGeometry &geometry,
                                          PhGeometryMaking &making) {
  auto ground = PhTerrain::read(geometry);
  if (!ground)
    making.report(PhDiagnostic::error(
        "It is no ground: only a Terrain or a Grid is, as long as its points "
        "go up and down alone and none are missing."));
  return ground;
}

} // namespace

// ── Terrain ──────────────────────────────────────────────────────────────────

PhGeometryTerrainNode::PhGeometryTerrainNode() : PhGeometryNode("Terrain") {}
PhGeometryTerrainNode::~PhGeometryTerrainNode() = default;

void PhGeometryTerrainNode::setSize(const PhVector2f &metres) {
  change(_size,
         PhVector2f(std::max(metres.x(), 0.01f), std::max(metres.y(), 0.01f)),
         "size");
}
PhRef<PhTextureResource> PhGeometryTerrainNode::picture() const {
  return _picture;
}
void PhGeometryTerrainNode::setPicture(PhRef<PhTextureResource> picture) {
  if (_picture.get() == picture.get())
    return;
  _picture = std::move(picture);
  notifyPropertyChanged("picture");
}
bool PhGeometryTerrainNode::hasPicture() const {
  return _picture.get() != nullptr;
}
std::vector<PhRef<PhResource>> PhGeometryTerrainNode::resources() const {
  return {PhRef<PhResource>(_picture)};
}

PhGeometryNode::Geometry
PhGeometryTerrainNode::make(PhGeometryMaking &making) const {
  // Along the longer side, and as large along the other.
  const float cell = std::max(_size.x(), _size.y()) / float(_cells);
  const auto count = [&](float side) {
    return std::clamp(int(std::lround(side / cell)), 1, _cells);
  };
  const Geometry flat = PhGeometryModify::grid(
      _size.x(), _size.y(), count(_size.x()), count(_size.y()));
  if (!_picture)
    return flat;
  const auto image = _picture->acquireImage();
  const auto high = image
                        ? PhHeightField::read(*image, PhVector2f(_size * 0.5f),
                                              _height, _middle, MostCells + 1)
                        : nullptr;
  auto ground = PhTerrain::read(*flat);
  if (!high || !ground) {
    making.report(PhDiagnostic::error("The picture cannot be read."));
    return nullptr;
  }
  for (int z = 0; z < ground->rows; ++z)
    for (int x = 0; x < ground->columns; ++x)
      ground->heights[ground->index(x, z)] =
          high->at(ground->first.x() + ground->step.x() * float(x),
                   ground->first.y() + ground->step.y() * float(z));
  return PhTerrain::write(flat, *ground);
}

// ── What is done to it ───────────────────────────────────────────────────────

PhGeometryNode::Geometry
PhGeometryGroundNode::make(PhGeometryMaking &making) const {
  const Geometry from = making.input("geometry");
  if (from->isEmpty()) {
    making.report(PhDiagnostic::info("Nothing is wired into \"geometry\"."));
    return from;
  }
  auto ground = groundOf(*from, making);
  if (!ground)
    return nullptr;
  const auto much = making.where(*from, Part::Points, where());
  if (!much)
    return nullptr;
  const PhTerrain::Ground was = *ground;
  if (!shape(*ground, *much, making))
    return nullptr;
  Geometry made = PhTerrain::write(from, *ground);
  auto told = std::make_shared<PhGeometry>(*made);
  tell(*told, was, *ground);
  return told;
}

PhGeometryTerrainNoiseNode::PhGeometryTerrainNoiseNode()
    : PhGeometryGroundNode("Terrain Noise") {}
bool PhGeometryTerrainNoiseNode::shape(PhTerrain::Ground &ground,
                                       const std::vector<float> &much,
                                       PhGeometryMaking &) const {
  PhTerrain::addNoise(ground, _noise, much);
  return true;
}

PhGeometryTerracesNode::PhGeometryTerracesNode()
    : PhGeometryGroundNode("Terraces") {}
bool PhGeometryTerracesNode::shape(PhTerrain::Ground &ground,
                                   const std::vector<float> &much,
                                   PhGeometryMaking &) const {
  PhTerrain::terrace(ground, _terraces, much);
  return true;
}

PhGeometryFitTerrainNode::PhGeometryFitTerrainNode()
    : PhGeometryGroundNode("Fit Terrain") {
  addInput("to", "geometry");
}
bool PhGeometryFitTerrainNode::shape(PhTerrain::Ground &ground,
                                     const std::vector<float> &much,
                                     PhGeometryMaking &making) const {
  const Geometry to = PhGeometryModify::written(making.input("to"));
  if (to->isEmpty())
    making.report(PhDiagnostic::info(
        "Wire what the ground is to go by into \"to\": the line of a road, or "
        "the floor of a house."));
  else
    PhTerrain::fit(ground, *to, _fitting, much);
  return true;
}

PhGeometryErodeNode::PhGeometryErodeNode() : PhGeometryGroundNode("Erode") {}
bool PhGeometryErodeNode::shape(PhTerrain::Ground &ground,
                                const std::vector<float> &much,
                                PhGeometryMaking &) const {
  PhTerrain::erode(ground, _rain, much);
  return true;
}
void PhGeometryErodeNode::tell(PhGeometry &made, const PhTerrain::Ground &was,
                               const PhTerrain::Ground &is) const {
  std::vector<float> worn(is.count()), settled(is.count());
  for (size_t i = 0; i < is.count(); ++i) {
    const float change = is.heights[i] - was.heights[i];
    worn[i] = std::max(-change, 0.0f);
    settled[i] = std::max(change, 0.0f);
  }
  made.setColumn(Part::Points, "worn", std::move(worn));
  made.setColumn(Part::Points, "settled", std::move(settled));
}

PhGeometrySlumpNode::PhGeometrySlumpNode() : PhGeometryGroundNode("Slump") {}
bool PhGeometrySlumpNode::shape(PhTerrain::Ground &ground,
                                const std::vector<float> &much,
                                PhGeometryMaking &) const {
  PhTerrain::slump(ground, _slump, much);
  return true;
}
void PhGeometrySlumpNode::tell(PhGeometry &made, const PhTerrain::Ground &was,
                               const PhTerrain::Ground &is) const {
  std::vector<float> settled(is.count());
  for (size_t i = 0; i < is.count(); ++i)
    settled[i] = std::max(is.heights[i] - was.heights[i], 0.0f);
  made.setColumn(Part::Points, "settled", std::move(settled));
}

// ── Terrain Values ───────────────────────────────────────────────────────────

PhGeometryTerrainValuesNode::PhGeometryTerrainValuesNode()
    : PhGeometryNode("Terrain Values") {
  addInput("geometry", "geometry");
}

PhGeometryNode::Geometry
PhGeometryTerrainValuesNode::make(PhGeometryMaking &making) const {
  const Geometry from = making.input("geometry");
  if (from->isEmpty()) {
    making.report(PhDiagnostic::info("Nothing is wired into \"geometry\"."));
    return from;
  }
  const auto ground = groundOf(*from, making);
  if (!ground)
    return nullptr;
  PhTerrain::Look look = PhTerrain::look(*ground, _reach);
  const auto [low, high] = std::ranges::minmax(ground->heights);
  std::vector<float> heights(ground->count());
  for (size_t i = 0; i < heights.size(); ++i)
    heights[i] = high > low ? (ground->heights[i] - low) / (high - low) : 0.0f;
  auto made = std::make_shared<PhGeometry>(*from);
  made->setColumn(Part::Points, "height", std::move(heights));
  made->setColumn(Part::Points, "slope", std::move(look.slope));
  made->setColumn(Part::Points, "hollow", std::move(look.hollow));
  made->setColumn(Part::Points, "flow", std::move(look.flow));
  return made;
}

PH_REGISTRATION {
  using Terrain = PhGeometryTerrainNode;
  PhType<Terrain>("GeometryTerrainNode")
      .module("Geometry")
      .constructor<>()
      .base<PhGeometryNode>()
      .typeMeta(PhMeta::Label, "Terrain")
      .typeMeta(PhMeta::Category, "Geometry")
      .typeMeta(PhMeta::Description,
                "Ground to start from: flat, or as high as a picture is "
                "bright. It is a grid of points, so all that is done to points "
                "can be done to it.")
      .property("size", &Terrain::size, &Terrain::setSize)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description, "Its sides, along x and z.")
      .property("cells", &Terrain::cells, &Terrain::setCells)
      .meta(PhMeta::Min, 2)
      .meta(PhMeta::Max, Terrain::MostCells)
      .meta(PhMeta::Description,
            "How many cells its longer side has. Twice as many are four times "
            "the work of all that follows: 512 and more are for when it is as "
            "it should be.")
      .property("picture", &Terrain::picture, &Terrain::setPicture)
      .meta(PhMeta::Description,
            "How high it is, brighter being higher: a file. None leaves it "
            "flat.")
      .readOnlyProperty("hasPicture", &Terrain::hasPicture)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Transient)
      .property("height", &Terrain::height, &Terrain::setHeight)
      .meta(PhMeta::Step, 1)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::EditorVisibleWhen, "hasPicture")
      .meta(PhMeta::Description, "How much higher white is than black.")
      .property("middle", &Terrain::middle, &Terrain::setMiddle)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Widget, "slider")
      .meta(PhMeta::EditorVisibleWhen, "hasPicture")
      .meta(PhMeta::Description, "How bright it is where y is 0.");

  PhType<PhGeometryGroundNode>("GeometryGroundNode")
      .module("Geometry")
      .base<PhGeometryWhereNode>();

  PhEnum<PhTerrain::Rough>("TerrainRough")
      .module("Geometry")
      .value("Hills", PhTerrain::Rough::Hills)
      .value("Ridges", PhTerrain::Rough::Ridges)
      .value("Billows", PhTerrain::Rough::Billows);

  using Noise = PhGeometryTerrainNoiseNode;
  using N = Noise::Noise;
  PhType<Noise>("GeometryTerrainNoiseNode")
      .module("Geometry")
      .constructor<>()
      .base<PhGeometryGroundNode>()
      .typeMeta(PhMeta::Label, "Terrain Noise")
      .typeMeta(PhMeta::Category, "Geometry")
      .typeMeta(PhMeta::Description,
                "Hills or mountains on ground, on top of what it has. Several "
                "after each other make a richer one.")
      .property(
          "kind", [](const Noise &n) { return n.noise().kind; },
          [](Noise &n, PhTerrain::Rough v) { n.set(&N::kind, v, "kind"); })
      .meta(PhMeta::Description,
            "Hills are round, Ridges are mountains, and Billows are dunes and "
            "boulders.")
      .property(
          "height", [](const Noise &n) { return n.noise().height; },
          [](Noise &n, float v) { n.set(&N::height, v, "height"); })
      .meta(PhMeta::Step, 1)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description, "About how high they are.")
      .property(
          "size", [](const Noise &n) { return n.noise().size; },
          [](Noise &n, float v) {
            n.set(&N::size, std::max(v, 0.001f), "size");
          })
      .meta(PhMeta::Min, 0.001)
      .meta(PhMeta::Step, 1)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description, "How wide the largest are.")
      .property(
          "detail", [](const Noise &n) { return n.noise().detail; },
          [](Noise &n, int v) {
            n.set(&N::detail, std::clamp(v, 1, 12), "detail");
          })
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, 12)
      .meta(PhMeta::Description,
            "How many layers there are, each half as large as the last.")
      .property(
          "roughness", [](const Noise &n) { return n.noise().roughness; },
          [](Noise &n, float v) {
            n.set(&N::roughness, std::clamp(v, 0.0f, 1.0f), "roughness");
          })
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Widget, "slider")
      .meta(PhMeta::Description, "How high the small ones are.")
      .property(
          "warp", [](const Noise &n) { return n.noise().warp; },
          [](Noise &n, float v) { n.set(&N::warp, v, "warp"); })
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Description,
            "How much they are bent and pulled about, by their size.")
      .property(
          "offset", [](const Noise &n) { return n.noise().offset; },
          [](Noise &n, const PhVector2f &v) { n.set(&N::offset, v, "offset"); })
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description,
            "Another part of the same land. As far as the ground is wide it is "
            "the one beside it.")
      .property(
          "seed", [](const Noise &n) { return int(n.noise().seed); },
          [](Noise &n, int v) {
            n.set(&N::seed, uint32_t(std::max(v, 0)), "seed");
          })
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Description, "Another number is another land.");

  using Terraces = PhGeometryTerracesNode;
  using T = Terraces::Terraces;
  PhType<Terraces>("GeometryTerracesNode")
      .module("Geometry")
      .constructor<>()
      .base<PhGeometryGroundNode>()
      .typeMeta(PhMeta::Label, "Terraces")
      .typeMeta(PhMeta::Category, "Geometry")
      .typeMeta(PhMeta::Description,
                "Ground in steps: layered rock, or rice fields.")
      .property(
          "step", [](const Terraces &n) { return n.terraces().step; },
          [](Terraces &n, float v) {
            n.set(&T::step, std::max(v, 0.001f), "step");
          })
      .meta(PhMeta::Min, 0.001)
      .meta(PhMeta::Step, 0.5)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description, "How high each is.")
      .property(
          "sharpness", [](const Terraces &n) { return n.terraces().sharpness; },
          [](Terraces &n, float v) {
            n.set(&T::sharpness, std::clamp(v, 0.0f, 1.0f), "sharpness");
          })
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Widget, "slider")
      .meta(PhMeta::Description, "How steep it is from one to the next.")
      .property(
          "offset", [](const Terraces &n) { return n.terraces().offset; },
          [](Terraces &n, float v) { n.set(&T::offset, v, "offset"); })
      .meta(PhMeta::Step, 0.5)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description, "Moves them all up.");

  PhEnum<PhTerrain::Fit>("TerrainFit")
      .module("Geometry")
      .value("Level", PhTerrain::Fit::Level)
      .value("Raise", PhTerrain::Fit::Raise)
      .value("Lower", PhTerrain::Fit::Lower);

  using Fit = PhGeometryFitTerrainNode;
  using F = Fit::Fitting;
  PhType<Fit>("GeometryFitTerrainNode")
      .module("Geometry")
      .constructor<>()
      .base<PhGeometryGroundNode>()
      .typeMeta(PhMeta::Label, "Fit Terrain")
      .typeMeta(PhMeta::Category, "Geometry")
      .typeMeta(PhMeta::Description,
                "Makes ground as high as what is wired into \"to\": level "
                "along the line of a road or a river, or flat under a house.")
      .property(
          "way", [](const Fit &n) { return n.fitting().way; },
          [](Fit &n, PhTerrain::Fit v) { n.set(&F::way, v, "way"); })
      .meta(PhMeta::Description,
            "Level fills and cuts, Raise only fills, and Lower only cuts.")
      .property(
          // ⚠️ Not "width": that is how wide the box of any node is drawn.
          "lineWidth", [](const Fit &n) { return n.fitting().width; },
          [](Fit &n, float v) {
            n.set(&F::width, std::max(v, 0.0f), "lineWidth");
          })
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.5)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description,
            "How wide it is along a line, and round a point by itself. Faces "
            "are as large as they are.")
      .property(
          "blend", [](const Fit &n) { return n.fitting().blend; },
          [](Fit &n, float v) { n.set(&F::blend, std::max(v, 0.0f), "blend"); })
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.5)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description,
            "How far from there it goes over into the ground there was.")
      .property(
          "offset", [](const Fit &n) { return n.fitting().offset; },
          [](Fit &n, float v) { n.set(&F::offset, v, "offset"); })
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description,
            "So much higher than the shape: below 0 it is the bed of a river.");

  using Erode = PhGeometryErodeNode;
  using R = Erode::Rain;
  PhType<Erode>("GeometryErodeNode")
      .module("Geometry")
      .constructor<>()
      .base<PhGeometryGroundNode>()
      .typeMeta(PhMeta::Label, "Erode")
      .typeMeta(PhMeta::Category, "Geometry")
      .typeMeta(PhMeta::Description,
                "Rain that runs down ground, cuts valleys into it and leaves "
                "what it carried where it slows down. Each point gets a value "
                "\"worn\" and one \"settled\", in metres, to colour it by.")
      .property(
          "amount", [](const Erode &n) { return n.rain().amount; },
          [](Erode &n, float v) {
            n.set(&R::amount, std::clamp(v, 0.0f, 20.0f), "amount");
          })
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 20)
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Description,
            "How much rain falls. Twice as much takes twice as long.")
      .property(
          "strength", [](const Erode &n) { return n.rain().strength; },
          [](Erode &n, float v) {
            n.set(&R::strength, std::clamp(v, 0.0f, 1.0f), "strength");
          })
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Widget, "slider")
      .meta(PhMeta::Description, "How soft the ground is.")
      .property(
          "carries", [](const Erode &n) { return n.rain().carries; },
          [](Erode &n, float v) {
            n.set(&R::carries, std::clamp(v, 0.0f, 1.0f), "carries");
          })
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Widget, "slider")
      .meta(PhMeta::Description,
            "How much the water takes with it: more cuts deeper valleys.")
      .property(
          "settles", [](const Erode &n) { return n.rain().settles; },
          [](Erode &n, float v) {
            n.set(&R::settles, std::clamp(v, 0.0f, 1.0f), "settles");
          })
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Widget, "slider")
      .meta(PhMeta::Description,
            "How soon it leaves that again: more fills the valley floors.")
      .property(
          "angle", [](const Erode &n) { return n.rain().angle; },
          [](Erode &n, float v) {
            n.set(&R::angle, std::clamp(v, 1.0f, 89.0f), "angle");
          })
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, 89)
      .meta(PhMeta::Unit, "deg")
      .meta(PhMeta::Description, "What is steeper than this slides down.")
      .property(
          "seed", [](const Erode &n) { return int(n.rain().seed); },
          [](Erode &n, int v) {
            n.set(&R::seed, uint32_t(std::max(v, 0)), "seed");
          })
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Description, "Other drops of the same rain.");

  using Slump = PhGeometrySlumpNode;
  using S = Slump::Slump;
  PhType<Slump>("GeometrySlumpNode")
      .module("Geometry")
      .constructor<>()
      .base<PhGeometryGroundNode>()
      .typeMeta(PhMeta::Label, "Slump")
      .typeMeta(PhMeta::Category, "Geometry")
      .typeMeta(PhMeta::Description,
                "Ground that is too steep slides down, as sand and scree do. "
                "Each point gets a value \"settled\": how much came to it, in "
                "metres.")
      .property(
          "angle", [](const Slump &n) { return n.slump().angle; },
          [](Slump &n, float v) {
            n.set(&S::angle, std::clamp(v, 0.0f, 89.0f), "angle");
          })
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 89)
      .meta(PhMeta::Unit, "deg")
      .meta(PhMeta::Description,
            "How steep it can stay: 30 is dry sand, 40 is scree.")
      .property(
          "passes", [](const Slump &n) { return n.slump().passes; },
          [](Slump &n, int v) {
            n.set(&S::passes, std::clamp(v, 0, 2000), "passes");
          })
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 2000)
      .meta(PhMeta::Description,
            "How long it goes on: it slides no further than a cell in each.");

  using Values = PhGeometryTerrainValuesNode;
  PhType<Values>("GeometryTerrainValuesNode")
      .module("Geometry")
      .constructor<>()
      .base<PhGeometryNode>()
      .typeMeta(PhMeta::Label, "Terrain Values")
      .typeMeta(PhMeta::Category, "Geometry")
      .typeMeta(PhMeta::Description,
                "Tells each point of ground what it is like there, to go by "
                "in a formula: \"height\" from 0 to 1, \"slope\" in degrees, "
                "\"hollow\" from -1 on a ridge to 1 in a gully, and \"flow\" "
                "from 0 to 1, how much water comes by. Trees where slope < 25, "
                "or a river where flow > 0.6.")
      .property("reach", &Values::reach, &Values::setReach)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.5)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description,
            "How far around a point its hollow is about: more finds the "
            "valleys rather than the gullies.");
}
