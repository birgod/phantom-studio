#include "resource/particle/PhParticleResource.hpp"

#include "asset/PhAssetMeta.hpp"
#include "reflection/PhReflection.hpp"
#include "render/PhLiquidSurface.hpp"
#include "render/PhPointLinks.hpp"
#include "resource/3d/PhMesh3dResource.hpp"
#include "resource/3d/PhSurfaceMaterial3dResource.hpp"
#include "resource/color/PhColorLutResource.hpp"
#include "resource/graph/PhParticleGraphResource.hpp"
#include "resource/texture/PhTextureResource.hpp"

#include <algorithm>
#include <utility>

PhParticleResource::PhParticleResource()
    : _settings(std::make_shared<const PhParticleSettings>()) {}
PhParticleResource::~PhParticleResource() = default;

void PhParticleResource::setSettings(PhParticleSettings settings) {
  settings.maxParticles =
      std::clamp(settings.maxParticles, 1, PhParticleSettings::MaxParticles);
  settings.rate = std::max(settings.rate, 0.0f);
  settings.softness = std::max(settings.softness, 0.0f);
  settings.lighting = std::clamp(settings.lighting, 0.0f, 1.0f);
  settings.roundness = std::clamp(settings.roundness, 0.0f, 1.0f);
  settings.trail = std::max(settings.trail, 0.0f);
  settings.neighborDistance = std::max(settings.neighborDistance, 0.0f);
  settings.linkDistance = std::max(settings.linkDistance, 0.0f);
  settings.linkMost =
      std::clamp(settings.linkMost, 1, int(PhPointLinks::MostOfEach));
  settings.burst = std::clamp(settings.burst, 0, settings.MaxParticles);
  _settings.set(std::make_shared<const PhParticleSettings>(settings));
  markDirty();
  notifyPropertyChanged();
}

bool PhParticleResource::isLiquid() const {
  return settings()->matter == PhParticleMatter::Liquid;
}

void PhParticleResource::setLiquid(bool liquid) {
  if (liquid == isLiquid())
    return;
  PhParticleSettings changed = *settings();
  changed.matter = liquid ? PhParticleMatter::Liquid : PhParticleMatter::None;
  setSettings(std::move(changed));
}

PhRef<PhTextureResource> PhParticleResource::texture() const {
  return _texture;
}

void PhParticleResource::setTexture(PhRef<PhTextureResource> texture) {
  if (_texture.shared() == texture.shared())
    return;
  _texture = std::move(texture);
  markDirty();
  notifyPropertyChanged("texture");
}

PhRef<PhMesh3dResource> PhParticleResource::mesh() const { return _mesh; }

void PhParticleResource::setMesh(PhRef<PhMesh3dResource> mesh) {
  if (_mesh.shared() == mesh.shared())
    return;
  _mesh = std::move(mesh);
  markDirty();
  notifyPropertyChanged("mesh");
}

PhRef<PhSurfaceMaterial3dResource> PhParticleResource::material() const {
  return _material;
}

void PhParticleResource::setMaterial(
    PhRef<PhSurfaceMaterial3dResource> material) {
  if (_material.shared() == material.shared())
    return;
  _material = std::move(material);
  markDirty();
  notifyPropertyChanged("material");
}

PhRef<PhParticleGraphResource> PhParticleResource::graph() const {
  return std::dynamic_pointer_cast<PhParticleGraphResource>(_graph.graph());
}

void PhParticleResource::setGraph(PhRef<PhParticleGraphResource> graph) {
  if (!_graph.setGraph(graph.shared()))
    return;
  markDirty();
  notifyPropertyChanged("graph");
  // What there is to set comes from the graph.
  notifyPropertyChanged("graphParameters");
  notifyPropertyChanged("graphTextures");
  notifyPropertyChanged("graphLuts");
}

void PhParticleResource::setGraphValues(const PhVariant &values) {
  _graph.setValues(values);
  markDirty();
  notifyPropertyChanged("graphValues");
}

void PhParticleResource::setGraphValue(const std::string &name,
                                       const PhVariant &value) {
  _graph.setValue(name, value);
  markDirty();
  notifyPropertyChanged("graphValues");
}

void PhParticleResource::setGraphTextures(
    const PhShaderGraphInputs::Textures &textures) {
  _graph.setTextures(textures);
  markDirty();
  notifyPropertyChanged("graphTextures");
}

void PhParticleResource::setGraphTexture(
    const std::string &name, std::shared_ptr<PhTextureResource> texture) {
  _graph.setTexture(name, std::move(texture));
  markDirty();
  notifyPropertyChanged("graphTextures");
}

void PhParticleResource::setGraphLuts(const PhShaderGraphInputs::Luts &luts) {
  _graph.setLuts(luts);
  markDirty();
  notifyPropertyChanged("graphLuts");
}

void PhParticleResource::setGraphLut(const std::string &name,
                                     std::shared_ptr<PhColorLutResource> lut) {
  _graph.setLut(name, std::move(lut));
  markDirty();
  notifyPropertyChanged("graphLuts");
}

namespace {

// One of the settings, read and written as a property of the asset.
template <auto Member> auto read() {
  return [](const PhParticleResource &particles) {
    return (*particles.settings()).*Member;
  };
}
template <auto Member> auto write() {
  return [](PhParticleResource &particles, const auto &value) {
    PhParticleSettings settings = *particles.settings();
    settings.*Member = value;
    particles.setSettings(std::move(settings));
  };
}

} // namespace

PH_REGISTRATION {
  using S = PhParticleSettings;
  PhType<PhParticleResource>("ParticleResource")
      .module("Resource")
      .constructor<>()
      .base<PhResource>()
      .typeMeta(PhMeta::Category, "Effects")
      .typeMeta(PhMeta::Creatable)
      .typeMeta(PhMeta::Extensions, "particles")
      .typeMeta(PhMeta::AssetIcon, "sparkles")
      .typeMeta(PhMeta::AssetColor, "#e0a458")
      .typeMeta(PhMeta::Description,
                "A kind of particle: how it is born, moves, ages and looks. "
                "A Particles component sends them out.")
      .property("graph", &PhParticleResource::graph,
                &PhParticleResource::setGraph)
      .meta(PhMeta::Description,
            "A particle graph that has its say in how they are born and move, "
            "on top of what is set here.")
      .readOnlyProperty("hasGraph",
                        [](const PhParticleResource &p) {
                          return static_cast<bool>(p.graph());
                        })
      .meta(PhMeta::Transient)
      .meta(PhMeta::EditorVisible, false)
      .property("graphValues", &PhParticleResource::graphValues,
                &PhParticleResource::setGraphValues)
      .meta(PhMeta::Widget, "parameters")
      .meta(PhMeta::WidgetSource, "graphParameters")
      .meta(PhMeta::EditorVisibleWhen, "hasGraph")
      .meta(PhMeta::Description,
            "An object by the names the graph gives its values: a number, or "
            "a list of them for a vector or a colour (as seen on screen, 0 to "
            "1). One left out has the graph's own default.")
      .property("graphTextures", &PhParticleResource::graphTextures,
                &PhParticleResource::setGraphTextures)
      .meta(PhMeta::PictureUse, "Any")
      .meta(PhMeta::EditorVisibleWhen, "hasGraph")
      .meta(PhMeta::Description,
            "The textures the graph names, by those names.")
      .property("graphLuts", &PhParticleResource::graphLuts,
                &PhParticleResource::setGraphLuts)
      .meta(PhMeta::EditorVisibleWhen, "hasGraphLuts")
      .meta(PhMeta::Description,
            "The colour lookup tables the graph names, by those names.")
      .readOnlyProperty(
          "hasGraphLuts",
          [](const PhParticleResource &p) { return p.graphInputs().hasLuts(); })
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Transient)
      .readOnlyProperty("graphParameters", &PhParticleResource::graphParameters)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description,
            "The values the graph has: a list of {name, type, description, "
            "default}.")
      .method("setGraphValue", &PhParticleResource::setGraphValue)
      .params({"name", "value"})
      .meta(PhMeta::Description,
            "Set one value; no value is the graph's own default again.")
      .method("setGraphTexture", &PhParticleResource::setGraphTexture)
      .params({"name", "texture"})
      .method("setGraphLut", &PhParticleResource::setGraphLut)
      .params({"name", "lut"})
      .property("rate", read<&S::rate>(), write<&S::rate>())
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1000000)
      .meta(PhMeta::Step, 10)
      .meta(PhMeta::Unit, "/s")
      .meta(PhMeta::Description, "How many are born a second.")
      .property("burst", read<&S::burst>(), write<&S::burst>())
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 4000000)
      .meta(PhMeta::Description, "How many come at once when the emitter "
                                 "begins, and again at every loop; or at each "
                                 "Source Event.")
      .property("maxParticles", read<&S::maxParticles>(),
                write<&S::maxParticles>())
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, 4000000)
      .meta(PhMeta::Description,
            "Room for how many alive at a time, 48 bytes each on the GPU. When "
            "more are, the oldest go early.")
      .property("lifetime", read<&S::lifetime>(), write<&S::lifetime>())
      .meta(PhMeta::Min, 0.01)
      .meta(PhMeta::Max, 600)
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Description,
            "How long each lives: a random time between the two.")
      .property("shape", read<&S::shape>(), write<&S::shape>())
      .meta(PhMeta::Description,
            "Where they are born, and which way they set off: a sphere's "
            "outwards, a cone's up (+Y) and leaning out towards its rim, the "
            "others' up.")
      .property("shapeSize", read<&S::shapeSize>(), write<&S::shapeSize>())
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Description,
            "The shape's size: X is the radius of a sphere, a cone's base and "
            "a circle, and the length of a line; a box takes all three.")
      .property("surfaceOnly", read<&S::surfaceOnly>(),
                write<&S::surfaceOnly>())
      .meta(PhMeta::Description, "Born on the shape's surface (a circle's rim) "
                                 "rather than anywhere inside.")
      .property("spread", read<&S::spread>(), write<&S::spread>())
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 180)
      .meta(PhMeta::Unit, "°")
      .meta(PhMeta::Description, "How far from its direction each may set off, "
                                 "and how far out a cone leans at its rim.")
      .property("speed", read<&S::speed>(), write<&S::speed>())
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Unit, "m/s")
      .meta(PhMeta::Description,
            "How fast each sets off: a random speed between the two.")
      .property("gravity", read<&S::gravity>(), write<&S::gravity>())
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Unit, "m/s²")
      .meta(PhMeta::Description, "A steady acceleration. Earth's is -9.81 on "
                                 "Y; smoke rises with a little on +Y.")
      .property("drag", read<&S::drag>(), write<&S::drag>())
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Unit, "/s")
      .meta(PhMeta::Description,
            "How quickly the air takes them along: 0 is no air, 1 loses most "
            "of the speed in a second or two.")
      .property("wind", read<&S::wind>(), write<&S::wind>())
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Unit, "m/s")
      .meta(PhMeta::Description,
            "The air's own velocity. It carries them only where there is Drag.")
      .property("turbulence", read<&S::turbulence>(), write<&S::turbulence>())
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Unit, "m/s²")
      .meta(PhMeta::Description,
            "How strongly swirls push them about. 0 is none.")
      .property("turbulenceSize", read<&S::turbulenceSize>(),
                write<&S::turbulenceSize>())
      .meta(PhMeta::Min, 0.001)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description, "How large a swirl is.")
      .property("turbulenceSpeed", read<&S::turbulenceSpeed>(),
                write<&S::turbulenceSpeed>())
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Description, "How quickly the swirls change.")
      .property("vortex", read<&S::vortex>(), write<&S::vortex>())
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Unit, "m/s²")
      .meta(PhMeta::Description, "An acceleration round the emitter's up axis; "
                                 "below 0 the other way round.")
      .property("attraction", read<&S::attraction>(), write<&S::attraction>())
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Unit, "m/s²")
      .meta(PhMeta::Description,
            "An acceleration towards the emitter; below 0 away from it.")
      .property("returnStrength", read<&S::returnStrength>(),
                write<&S::returnStrength>())
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 1)
      .meta(PhMeta::Unit, "/s²")
      .meta(PhMeta::Description,
            "How strongly each is drawn back to where on the shape or the "
            "emitter's Source it was born, as that moves and bends: with a "
            "long Lifetime, forces scatter the shape and it comes together "
            "again. 10 takes about two seconds, 100 less than one. 0 is not "
            "at all.")
      .property("returnDamping", read<&S::returnDamping>(),
                write<&S::returnDamping>())
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Description,
            "How each comes to rest there: 1 without swinging past, less "
            "swings, 0 for good.")
      .property("collision", read<&S::collision>(), write<&S::collision>())
      .meta(PhMeta::Description,
            "What comes of running into the scene's colliders, in 3D: Bounce "
            "comes off them, slides and lies, Die ends there. They meet "
            "every shape, and no triggers: the nearest 32. A mesh's they meet "
            "as a grid of about 64 cells a side has "
            "it: one that is not closed, and a wall thinner than a cell, is "
            "about a cell thick.")
      .property("bounce", read<&S::bounce>(), write<&S::bounce>())
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::EditorVisibleWhen, "collision")
      .meta(PhMeta::EditorVisibleEquals, PhParticleCollision::Bounce)
      .meta(PhMeta::Description, "How much of the speed into what they hit "
                                 "they come back with.")
      .property("friction", read<&S::friction>(), write<&S::friction>())
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::EditorVisibleWhen, "collision")
      .meta(PhMeta::EditorVisibleEquals, PhParticleCollision::Bounce)
      .meta(PhMeta::Description,
            "How much what they hit holds them back along it. 0 is ice.")
      .property("collisionSize", read<&S::collisionSize>(),
                write<&S::collisionSize>())
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Description,
            "How large they are to what they hit, as a part of their size: 1 "
            "is a ball as wide as they are drawn, 0 a point.")
      .property("neighborDistance", read<&S::neighborDistance>(),
                write<&S::neighborDistance>())
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description,
            "How near two of one emitter are when Repulsion, Cohesion and "
            "Alignment act on them. Finding who is near takes the GPU longer "
            "the more there are within it: keep it to a few neighbours.")
      .property("repulsion", read<&S::repulsion>(), write<&S::repulsion>())
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Unit, "m/s²")
      .meta(PhMeta::Description,
            "How strongly each pushes those near it away, less and less up to "
            "Neighbor Distance. 0 is not at all.")
      .property("cohesion", read<&S::cohesion>(), write<&S::cohesion>())
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Unit, "m/s²")
      .meta(PhMeta::Description,
            "How strongly each is drawn to the middle of those near it.")
      .property("alignment", read<&S::alignment>(), write<&S::alignment>())
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Unit, "/s")
      .meta(PhMeta::Description,
            "How quickly each takes after the way those near it go: with a "
            "little Repulsion and Cohesion, they fly as a flock.")
      .property("cruiseSpeed", read<&S::cruiseSpeed>(),
                write<&S::cruiseSpeed>())
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Unit, "m/s")
      .meta(PhMeta::Description,
            "The speed each comes back to by itself, whichever way it goes: "
            "what keeps a flock flying. 0 is none.")
      .property("matter", read<&S::matter>(), write<&S::matter>())
      .meta(PhMeta::Description,
            "They keep one another out of the way, as what they are: a Liquid "
            "fills what it is poured into and finds its level, Sand lies in "
            "heaps, Snow holds together, packs and breaks, Mud stays as it was "
            "pushed, Jelly goes back to how it was. Give them Gravity, a long "
            "Lifetime and a Collision, of which a little Friction. It takes "
            "the GPU many times as long as particles that pass through one "
            "another.")
      // What files had before there was more than one.
      .property("liquid", &PhParticleResource::isLiquid,
                &PhParticleResource::setLiquid)
      .meta(PhMeta::Transient)
      .meta(PhMeta::SavedAs, "matter")
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Description, "Matter is Liquid.")
      .readOnlyProperty("hasMatter",
                        [](const PhParticleResource &p) {
                          return p.settings()->matter != PhParticleMatter::None;
                        })
      .meta(PhMeta::Transient)
      .meta(PhMeta::EditorVisible, false)
      .readOnlyProperty("hasFirmness",
                        [](const PhParticleResource &p) {
                          return p.settings()->matter > PhParticleMatter::Sand;
                        })
      .meta(PhMeta::Transient)
      .meta(PhMeta::EditorVisible, false)
      .property("liquidSpacing", read<&S::liquidSpacing>(),
                write<&S::liquidSpacing>())
      .meta(PhMeta::Label, "Spacing")
      .meta(PhMeta::EditorVisibleWhen, "hasMatter")
      .meta(PhMeta::Min, 0.001)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description,
            "How far apart those of a Matter are at rest: a litre is 8 of them "
            "at 0.05, 1000 at 0.01. Size is best a little larger.")
      .property("reposeAngle", read<&S::reposeAngle>(),
                write<&S::reposeAngle>())
      .meta(PhMeta::EditorVisibleWhen, "matter")
      .meta(PhMeta::EditorVisibleEquals, PhParticleMatter::Sand)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 60)
      .meta(PhMeta::Step, 1)
      .meta(PhMeta::Unit, "°")
      .meta(PhMeta::Description,
            "How steep sand can lie: about 30 for round grains, 40 for gravel.")
      .property("clumping", read<&S::clumping>(), write<&S::clumping>())
      .meta(PhMeta::EditorVisibleWhen, "matter")
      .meta(PhMeta::EditorVisibleEquals, PhParticleMatter::Sand)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Description,
            "How sand holds together: 0 is dry, 1 is wet enough to build with.")
      .property("firmness", read<&S::firmness>(), write<&S::firmness>())
      .meta(PhMeta::EditorVisibleWhen, "hasFirmness")
      .meta(PhMeta::Min, 0.01)
      .meta(PhMeta::Step, 0.5)
      .meta(PhMeta::Unit, "kPa")
      .meta(PhMeta::Description,
            "How hard snow is to press, how stiff jelly is, or what mud bears "
            "before it gives: 1 is what 10 cm of water weigh on what is under "
            "them. What stands higher sags the more.")
      .property("viscosity", read<&S::viscosity>(), write<&S::viscosity>())
      .meta(PhMeta::EditorVisibleWhen, "matter")
      .meta(PhMeta::EditorVisibleEquals, PhParticleMatter::Liquid)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Unit, "/s")
      .meta(PhMeta::Description,
            "How quickly each part of a liquid takes after the way those round "
            "it go: about 1 for water, 30 and more for syrup.")
      .property("surfaceTension", read<&S::surfaceTension>(),
                write<&S::surfaceTension>())
      .meta(PhMeta::EditorVisibleWhen, "matter")
      .meta(PhMeta::EditorVisibleEquals, PhParticleMatter::Liquid)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.5)
      .meta(PhMeta::Unit, "m/s²")
      .meta(PhMeta::Description,
            "How strongly a liquid holds together: it gathers in drops and "
            "strands instead of spraying. 0 is not at all.")
      .property("liquidSurface", read<&S::liquidSurface>(),
                write<&S::liquidSurface>())
      .meta(PhMeta::Label, "As One Surface")
      .meta(PhMeta::EditorVisibleWhen, "hasMatter")
      .meta(PhMeta::Description,
            "The Matter is shown as one surface round all of it, made of the "
            "Material, in place of each particle by itself. In a 3D scene, and "
            "without a Mesh. Transmission in the Material is what water has. "
            "Its texture coordinates are metres along x and z.")
      .property("surfaceDetail", read<&S::surfaceDetail>(),
                write<&S::surfaceDetail>())
      .meta(PhMeta::EditorVisibleWhen, "liquidSurface")
      .meta(PhMeta::Min, PhLiquidSurface::LeastDetail)
      .meta(PhMeta::Max, PhLiquidSurface::MostDetail)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Description,
            "How large the cells the surface is made of are, as a part of the "
            "Spacing. Smaller is finer, and takes longer: half the size "
            "about eight times.")
      .property("surfaceSmoothing", read<&S::surfaceSmoothing>(),
                write<&S::surfaceSmoothing>())
      .meta(PhMeta::EditorVisibleWhen, "liquidSurface")
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, PhLiquidSurface::MostSmoothing)
      .meta(
          PhMeta::Description,
          "How many times the surface is evened out, for the particles not to "
          "show in it. A drop by itself stays as it is.")
      .property("size", read<&S::size>(), write<&S::size>())
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description,
            "How large each is: a random size between the two.")
      .property("sizeOverLife", read<&S::sizeOverLife>(),
                write<&S::sizeOverLife>())
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Description,
            "A factor on the size over each one's life: time 0 is its birth, 1 "
            "its end. No keys is 1.")
      .property("speedOverLife", read<&S::speedOverLife>(),
                write<&S::speedOverLife>())
      .meta(PhMeta::Description,
            "A factor on the speed over each one's life: time 0 is its birth, "
            "1 its end. No keys is 1.")
      .property("texture", &PhParticleResource::texture,
                &PhParticleResource::setTexture)
      .meta(PhMeta::Description,
            "What each one shows. A soft disc without one.")
      .property("mesh", &PhParticleResource::mesh, &PhParticleResource::setMesh)
      .meta(PhMeta::Description,
            "In 3D, each is a copy of this mesh, lit and casting a shadow, in "
            "place of a picture facing the camera. Size is then a factor on "
            "the mesh's own, and Texture, Blend and Softness do nothing.")
      .property("material", &PhParticleResource::material,
                &PhParticleResource::setMaterial)
      .meta(PhMeta::Description,
            "What the mesh is made of: plain white without one. The "
            "particle's colour multiplies it. An opaque one does not fade "
            "with the colour's alpha: let Size Over Life shrink it.")
      .property("color", read<&S::color>(), write<&S::color>())
      .meta(PhMeta::Description,
            "One end of the colours a particle takes its own from.")
      .property("colorTo", read<&S::colorTo>(), write<&S::colorTo>())
      .meta(PhMeta::Description, "The other end of them.")
      .property("colorOverLife", read<&S::colorOverLife>(),
                write<&S::colorOverLife>())
      .meta(PhMeta::Description, "What multiplies the colour over each one's "
                                 "life, its alpha the fading.")
      .property("brightness", read<&S::brightness>(), write<&S::brightness>())
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Description, "A factor on the light. Above 1 is brighter "
                                 "than white, which Bloom makes glow.")
      .property("blend", read<&S::blend>(), write<&S::blend>())
      .meta(PhMeta::Description,
            "Additive adds their light (fire, sparks); Alpha covers what is "
            "behind (smoke, dust): in 3D the near ones over the far, on a "
            "layer the newest over the oldest.")
      .property("softness", read<&S::softness>(), write<&S::softness>())
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description,
            "How far in front of a surface they begin to fade into it, so "
            "that smoke meets the ground without an edge. 0 cuts them off "
            "there. Only in 3D: a layer has no surfaces.")
      .property("lighting", read<&S::lighting>(), write<&S::lighting>())
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Description,
            "How much of their brightness is up to the scene's lights and the "
            "shadows they are in: 0 for sparks, which shine by themselves, 1 "
            "for dust and smoke. Only in 3D, and not of the lines between "
            "them; a mesh is lit as its material says.")
      .property("roundness", read<&S::roundness>(), write<&S::roundness>())
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Description,
            "How much the light on them is as on a ball: brighter on the side "
            "it comes from, darker on the other. 0 makes each as bright all "
            "over, as thin dust is. Of what Lighting leaves to the scene, so "
            "nothing without that.")
      .property("facing", read<&S::facing>(), write<&S::facing>())
      .meta(PhMeta::Description,
            "Billboard faces the camera; Stretched does too, and is drawn out "
            "along its flight; Ribbon is one band through all of them in the "
            "order they were born, which a moving emitter draws behind it. A "
            "mesh turns by Rotation and Spin, or with Stretched flies with "
            "its front (+Z) first.")
      .property("stretch", read<&S::stretch>(), write<&S::stretch>())
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::EditorVisibleWhen, "facing")
      .meta(PhMeta::EditorVisibleEquals, PhParticleFacing::Stretched)
      .meta(PhMeta::Description, "How much of its flight a stretched one is "
                                 "drawn out over, on top of its size.")
      .property("trail", read<&S::trail>(), write<&S::trail>())
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Description,
            "How much of the way it came each draws behind it, thinning and "
            "fading out. 0 is no trail. It is still seen for that long after "
            "the particle has died, which Max Particles counts.")
      .property("trailWidth", read<&S::trailWidth>(), write<&S::trailWidth>())
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Description,
            "How wide a trail begins, as a part of the particle's size.")
      .property("linkDistance", read<&S::linkDistance>(),
                write<&S::linkDistance>())
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description,
            "Draws a line between two that are nearer than this, fading out up "
            "to there. 0 is no lines. Only the oldest 500,000 have them.")
      .readOnlyProperty("isLinked",
                        [](const PhParticleResource &p) {
                          return p.settings()->linkDistance > 0.0f;
                        })
      .meta(PhMeta::Transient)
      .meta(PhMeta::EditorVisible, false)
      .property("linkMost", read<&S::linkMost>(), write<&S::linkMost>())
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, PhPointLinks::MostOfEach)
      .meta(PhMeta::EditorVisibleWhen, "isLinked")
      .meta(PhMeta::Description,
            "How many lines each has at most to younger ones: to the nearest.")
      .property("linkWidth", read<&S::linkWidth>(), write<&S::linkWidth>())
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.001)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::EditorVisibleWhen, "isLinked")
      .meta(PhMeta::Description,
            "How wide the lines are. One thinner than the picture can show is "
            "fainter instead.")
      .property("linkOpacity", read<&S::linkOpacity>(),
                write<&S::linkOpacity>())
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::EditorVisibleWhen, "isLinked")
      .meta(PhMeta::Description,
            "How much there is of a line between two in one place.")
      .property("rotation", read<&S::rotation>(), write<&S::rotation>())
      .meta(PhMeta::Unit, "°")
      .meta(PhMeta::EditorVisibleWhen, "facing")
      .meta(PhMeta::EditorVisibleEquals, PhParticleFacing::Billboard)
      .meta(PhMeta::Description,
            "How far each is turned at birth: a random angle between the two. "
            "A mesh turns about an axis of each one's own.")
      .property("spin", read<&S::spin>(), write<&S::spin>())
      .meta(PhMeta::Unit, "°/s")
      .meta(PhMeta::EditorVisibleWhen, "facing")
      .meta(PhMeta::EditorVisibleEquals, PhParticleFacing::Billboard)
      .meta(PhMeta::Description,
            "How fast each turns: a random speed between the two.")
      .property("sheetColumns", read<&S::sheetColumns>(),
                write<&S::sheetColumns>())
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, 64)
      .meta(PhMeta::Description,
            "The texture is a sheet of pictures: how many side by side.")
      .property("sheetRows", read<&S::sheetRows>(), write<&S::sheetRows>())
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, 64)
      .meta(PhMeta::Description, "How many rows of pictures the sheet has.")
      .property("sheetRate", read<&S::sheetRate>(), write<&S::sheetRate>())
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 1)
      .meta(PhMeta::Unit, "/s")
      .meta(PhMeta::Description,
            "How many of the sheet's pictures are shown a second. 0 plays the "
            "sheet once over each one's life.");
}
