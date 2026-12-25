#pragma once

#include "core/PhDiagnostic.hpp"
#include "core/PhRef.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"
#include "render/PhCopyEffector.hpp"
#include "render/PhMeshCopies.hpp"
#include "scene/3d/PhComponent3d.hpp"

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <type_traits>
#include <vector>

class PhTextureResource;

// What an effector that goes by a sound hears of it.
enum class PhCopyEffectorSound {
  Spectrum, // how loud it is at each height, 0 to 1
  Wave,     // the wave itself, -1 to 1
};

// The sound of a bus an effector goes by (PhCopyEffectorKind::Sound).
struct PH_API PhCopyEffectorHearing {
  std::string bus = "Master";
  PhCopyEffectorSound sound = PhCopyEffectorSound::Spectrum;
  int bands = 32;
  float lowest = 40.0f, highest = 12000.0f; // hertz
  // In decibels, what does nothing and what does all of it.
  float quietest = -60.0f, loudest = -12.0f;
  float falls = 60.0f;   // dB a second
  float seconds = 0.02f; // how much of the wave there is
};

// Moves, turns, sizes, colours, aims or hides the copies of a mesh
// (PhMeshCopiesComponent3d) that are near its node. Several work one after the
// other in document order, each on what the one before it left. The node's
// scale stretches the area and nothing else.
class PH_API PhCopyEffectorComponent3d : public PhComponent3d {
public:
  PhCopyEffectorComponent3d();
  ~PhCopyEffectorComponent3d() override;

  const PhCopyEffector &effector() const { return _effector; }
  // Of what is a falloff's, too.
  template <typename T, typename Of>
  void change(T Of::*member, const std::type_identity_t<T> &value,
              const char *property) {
    if (_effector.*member == value)
      return;
    _effector.*member = value;
    notifyPropertyChanged(property);
  }
  const PhFalloff &falloff() const { return _effector; }
  void setFalloffCurve(const PhAnimationChannel &curve);
  bool isLinear() const { return _effector.area == PhFalloffArea::Linear; }

  const PhCopyEffectorHearing &hearing() const { return _hearing; }
  template <typename T>
  void hear(T PhCopyEffectorHearing::*member, const T &value,
            const char *property) {
    if (_hearing.*member == value)
      return;
    _hearing.*member = value;
    notifyPropertyChanged(property);
  }
  std::string busOptions() const;
  // How loud each band is as the copies go by it: none before it has listened.
  std::vector<float> levels() const;

  // What a Picture effector looks at: also a video, or what a camera sees.
  PhRef<PhTextureResource> picture() const { return _picture; }
  void setPicture(PhRef<PhTextureResource> picture);

  // How the sound or the picture is doing.
  PhDiagnostic status() const { return _status.get(); }

  float radius() const { return _radius; }
  void setRadius(float radius);
  PhVector3f boxSize() const { return _boxSize; }
  void setBoxSize(const PhVector3f &size);
  // Of a Linear area, from nothing to all of it.
  float length() const { return _length; }
  void setLength(float length);
  // Bits: it works on the copies that share one of them
  // (PhMeshCopiesComponent3d::effectorMask).
  uint32_t group() const { return _group; }
  void setGroup(uint32_t group);

  // As it is at the scene's moment, in the world. Nothing where its node is
  // squashed flat or a number is none.
  std::optional<PhMeshCopies::Effector> placed() const;

  // Those that work on copies of `mask` in the tree `node` is in, the first
  // PhMeshCopies::MaxEffectors in document order.
  static std::vector<PhMeshCopies::Effector> reaching(const PhNode3d &node,
                                                      uint32_t mask);

  bool hasLiveContent() const override;
  void onUpdateContent() override;
  void renderGizmo(const PhEditorDrawContext &context) override;
  float pick(const PhPickContext &context) const override;
  bool pickRect(const PhRectPickContext &context) const override;

private:
  struct Ears;
  void listen();

  PhCopyEffector _effector;
  PhCopyEffectorHearing _hearing;
  std::unique_ptr<Ears> _ears; // while it goes by a sound
  std::shared_ptr<const std::vector<float>> _levels;
  PhRef<PhTextureResource> _picture;
  uint64_t _pictureVersion = 0;
  PhStatus _status;
  float _radius = 2.0f;
  PhVector3f _boxSize{4.0f, 4.0f, 4.0f};
  float _length = 4.0f;
  uint32_t _group = 1;
};
