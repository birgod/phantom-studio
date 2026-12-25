#pragma once

#include <core/PhRef.hpp>
#include <core/PhUvPlacement.hpp>
#include <scene/3d/PhComponent3d.hpp>
#include "PhBrowserHand.hpp"

#include <memory>
#include <optional>

class PhWebBrowserResource;

/**
 * @brief Lets a hand on the show use the web page that a thing in the scene
 * shows
 *
 * Beside a Media Player, or beside a mesh one of whose materials has the page
 * as its texture: a mouse and fingers go to the page, where they are on its
 * picture, however the surface is bent. A Media Player without this lets
 * pointers through to what is behind it, as it always has.
 *
 * Nothing is typed here; a page that needs letters brings its own keys.
 */
class PhWebBrowserInputComponent3d : public PhComponent3d {
public:
  PhWebBrowserInputComponent3d();
  ~PhWebBrowserInputComponent3d() override;

  // With none, the one that is shown beside it.
  PhRef<PhWebBrowserResource> page() const;
  void setPage(PhRef<PhWebBrowserResource> page);

  PhTouch3d touch(const PhPictureRay3d &ray) const override;
  void onPointerDown(const PhPointerEvent3d &event) override;
  void onPointerUp(const PhPointerEvent3d &event) override;
  void onPointerMove(const PhPointerEvent3d &event) override;
  void onPointerExit(const PhPointerEvent3d &event) override;
  void onPointerScroll(const PhPointerEvent3d &event) override;
  void onStop() override;

private:
  // The page, and how its picture lies on the surface.
  struct Shown {
    std::shared_ptr<PhWebBrowserResource> page;
    PhUvPlacement placement;
  };
  Shown shown() const;
  // Where on the picture, 0..1 from its top left, the pointer's line meets it.
  std::optional<PhVector2f> pictureAt(const PhPointerEvent3d &event,
                                      const Shown &shown) const;
  void tell(PhBrowserHand::Phase phase, const PhPointerEvent3d &event);

  PhRef<PhWebBrowserResource> _page;
  PhBrowserHand _hand;
  PhVector2f _last{0.0f, 0.0f}; // where it was on the picture, in its pixels
};
