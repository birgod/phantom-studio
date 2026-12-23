#pragma once

#include "core/PhRef.hpp"
#include "math/PhVector.hpp"
#include "scene/3d/PhPointerEvent3d.hpp"
#include "scene/PhPointerRouting.hpp"

#include <map>
#include <optional>
#include <vector>

class PhCameraComponent3d;
class PhComponent3d;
class PhNode3d;
class PhScene3d;

// The pointers on a 3D scene: what each is over and what it holds, found by
// the line from the camera it came through, and told to the components there
// (PhComponent3d::onPointerDown and the others) and to whoever watches a node
// (PhPointerBoard).
//
// A mouse moves many times in a step and a mesh of a million triangles takes a
// while to try: where one has moved to is looked for once a step, and what it
// presses, lets go of or scrolls at once.
class PhScenePointers3d {
public:
  explicit PhScenePointers3d(PhScene3d &scene) : _scene(scene) {}

  void take(const PhScenePointer &event);
  // At the beginning of a step: the moves that came since the last.
  void update();
  // The scene stopped: nothing is over or held any more, and no component is
  // told.
  void clear();

  // What the editor's view that hands its input to the scene looks through,
  // and how large it is, in the pixels it says a pointer is at.
  void setView(PhCameraComponent3d *camera, const PhVector2f &size);

private:
  using Chain = std::vector<PhRef<PhNode3d>>;
  struct Pointer {
    // The node that was hit and those it is in, innermost first.
    Chain over;
    Chain pressed;
    int button = 0;
    // As last told: where it is when it goes off everything.
    PhPointerEvent3d last;
    std::optional<PhScenePointer> move;
  };
  using Hook = void (PhComponent3d::*)(const PhPointerEvent3d &);

  std::optional<PhPictureRay3d> rayOf(const PhScenePointer &event) const;
  // Where it went since it was last looked for.
  void processMove(int id);
  void process(const PhScenePointer &event);
  static void tell(const Chain &nodes, const Chain &over, Hook hook,
                   const PhPointerEvent3d &event);
  static void report(const Pointer &pointer, float scroll);

  PhScene3d &_scene;
  PhRef<PhCameraComponent3d> _viewCamera;
  PhVector2f _viewSize{0.0f, 0.0f};
  std::map<int, Pointer> _pointers;
};
