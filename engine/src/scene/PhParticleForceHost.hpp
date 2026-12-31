#pragma once

#include "reflection/PhApi.hpp"
#include "reflection/PhReflection.hpp"
#include "render/PhParticleForce.hpp"
#include "scene/PhComponent.hpp"
#include "scene/PhFalloffProperties.hpp"
#include "scene/PhSceneMeta.hpp"
#include "scene/PhSceneNode.hpp"

#include <algorithm>
#include <cstdint>
#include <type_traits>
#include <vector>

class PhScene;

// The forces loaded in each scene, for its emitters to find without looking
// through all of its nodes.
class PH_API PhParticleForceRoll {
public:
  static void enter(const PhScene *scene, PhComponent *force);
  static void leave(PhComponent *force);
  // Only on the scene's own thread: they are its to change.
  static std::vector<PhComponent *> of(const PhScene *scene);
};

// A component that moves the particles of its scene: the same for each kind of
// scene, on that kind's component base. The kind says where it is and how
// large; the emitters come and ask (PhParticleHost).
template <typename Base> class PhParticleForceHost : public Base {
public:
  ~PhParticleForceHost() override { PhParticleForceRoll::leave(this); }

  const PhParticleForce &force() const { return _force; }
  // Of what is a falloff's, too.
  template <typename V, typename Of>
  void change(V Of::*member, std::type_identity_t<V> value,
              const char *property) {
    if (_force.*member == value)
      return;
    _force.*member = value;
    this->notifyPropertyChanged(property);
  }
  const PhFalloff &falloff() const { return _force; }
  void setFalloffCurve(const PhAnimationChannel &curve) {
    if (_force.hasCurve(curve))
      return;
    _force.falloffCurve = curve;
    this->notifyPropertyChanged("falloffCurve");
  }
  bool isLinear() const {
    return _force.hasArea() && _force.area == PhFalloffArea::Linear;
  }

  // Bits: it moves the particles of the emitters that share one of them
  // (PhParticleHost::forceMask).
  uint32_t group() const { return _group; }
  void setGroup(uint32_t group) {
    if (_group == group)
      return;
    _group = group;
    this->notifyPropertyChanged("group");
  }

  // Whether it moves the particles of an emitter of `mask` now.
  bool reaches(uint32_t mask) const {
    const PhSceneNode *node = this->ownerNode();
    return (_group & mask) && this->isEnabled() &&
           !this->hasFlag(PhComponentFlag::EditorOnly) && node &&
           node->isActiveInHierarchy();
  }

protected:
  // A node leaves and enters scenes unloaded.
  void onLoad() override {
    Base::onLoad();
    if (const PhSceneNode *node = this->ownerNode())
      PhParticleForceRoll::enter(node->scene(), this);
  }
  void onUnload() override {
    PhParticleForceRoll::leave(this);
    Base::onUnload();
  }

private:
  PhParticleForce _force;
  uint32_t _group = 1;
};

// What it has in common, on the type of one kind.
template <typename T> void phRegisterParticleForce(PhType<T> &type) {
  using F = PhParticleForce;
  using Kind = PhParticleForceKind;
  type.typeMeta(PhMeta::NodePreset, "Particle Force")
      .typeMeta(PhMeta::Description,
                "Moves the particles that come near: draws them in or drives "
                "them off, whirls them round, blows them along or ends them.")
      .property(
          "kind", [](const T &f) { return f.force().kind; },
          [](T &f, Kind kind) { f.change(&F::kind, kind, "kind"); })
      .meta(PhMeta::Description,
            "Attract: towards its middle. Vortex: round its axis. Wind: along "
            "with it. Turbulence: in swirls. Kill: they end there. Surface: "
            "to the surface of a mesh, in 3D. Field: along with the air of a "
            "Volume Field, in 3D.")
      .property(
          "area", [](const T &f) { return f.force().area; },
          [](T &f, PhFalloffArea area) { f.change(&F::area, area, "area"); })
      .meta(PhMeta::EditorVisibleWhen, "hasArea")
      .meta(PhMeta::Description,
            "Where it works. Linear: more and more along an axis, and all of "
            "it from there on.")
      .readOnlyProperty("hasArea",
                        [](const T &f) { return f.force().hasArea(); })
      .meta(PhMeta::Transient)
      .meta(PhMeta::EditorVisible, false)
      .readOnlyProperty("hasGrip",
                        [](const T &f) {
                          return f.force().kind == Kind::Wind ||
                                 f.force().kind == Kind::Surface ||
                                 f.force().kind == Kind::Field;
                        })
      .meta(PhMeta::Transient)
      .meta(PhMeta::EditorVisible, false)
      .readOnlyProperty("isPushing",
                        [](const T &f) { return f.force().kind != Kind::Kill; })
      .meta(PhMeta::Transient)
      .meta(PhMeta::EditorVisible, false)
      .readOnlyProperty("hasStrength",
                        [](const T &f) {
                          return f.force().kind != Kind::Kill &&
                                 f.force().kind != Kind::Field;
                        })
      .meta(PhMeta::Transient)
      .meta(PhMeta::EditorVisible, false)
      .property(
          "strength", [](const T &f) { return f.force().strength; },
          [](T &f, float strength) {
            f.change(&F::strength, strength, "strength");
          })
      .meta(PhMeta::EditorVisibleWhen, "hasStrength")
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Description,
            "How strong it is, in metres a second each second; a wind's is "
            "how fast it blows. Below 0 it works the other way: Attract "
            "and Surface drive them off.")
      .property(
          "grip", [](const T &f) { return f.force().grip; },
          [](T &f, float grip) {
            f.change(&F::grip, std::max(grip, 0.0f), "grip");
          })
      .meta(PhMeta::EditorVisibleWhen, "hasGrip")
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Description,
            "How fast the wind or the field's air takes them along. With a "
            "strength of 0 it "
            "slows them down. Surface: how fast it brakes them, for them to "
            "come to rest there; 0 has them swing through it.")
      .property(
          "turbulenceSize", [](const T &f) { return f.force().turbulenceSize; },
          [](T &f, float size) {
            f.change(&F::turbulenceSize, std::max(size, 1e-3f),
                     "turbulenceSize");
          })
      .meta(PhMeta::EditorVisibleWhen, "kind")
      .meta(PhMeta::EditorVisibleEquals, Kind::Turbulence)
      .meta(PhMeta::Min, 0.001)
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description, "How large a swirl is.")
      .property(
          "turbulenceSpeed",
          [](const T &f) { return f.force().turbulenceSpeed; },
          [](T &f, float speed) {
            f.change(&F::turbulenceSpeed, speed, "turbulenceSpeed");
          })
      .meta(PhMeta::EditorVisibleWhen, "kind")
      .meta(PhMeta::EditorVisibleEquals, Kind::Turbulence)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Description, "How fast the swirls change.")
      .property(
          "falloff", [](const T &f) { return f.force().falloff; },
          [](T &f, float falloff) {
            f.change(&F::falloff, std::clamp(falloff, 0.0f, 1.0f), "falloff");
          })
      .meta(PhMeta::EditorVisibleWhen, "isPushing")
      .meta(PhMeta::Widget, "slider")
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Description,
            "How softly it begins at the edge of its area: 0 all at once, 1 "
            "growing all the way to the middle, or to the surface.");
  phRegisterFalloff(type, "isPushing");
  type.property(
          "outside", [](const T &f) { return f.force().outside; },
          [](T &f, bool outside) { f.change(&F::outside, outside, "outside"); })
      .meta(PhMeta::Description,
            "Works all round its area in place of in it: with Kill it keeps "
            "them in.")
      .property("group", &T::group, &T::setGroup)
      .meta(PhMeta::Description,
            "Which emitters' particles it moves, a bit each: those with one "
            "of these in their Force Mask. Rigid Bodies have one, too, and "
            "Deformables.");
}
