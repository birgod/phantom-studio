#include "PhWebBrowserInputComponent3d.hpp"

#include <reflection/PhReflection.hpp>
#include <resource/3d/PhLitMaterial3dResource.hpp>
#include <resource/3d/PhPbrMaterial3dResource.hpp>
#include <resource/3d/PhUnlitMaterial3dResource.hpp>
#include <resource/texture/PhMediaTextureResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/components/PhMediaPlayerComponent3d.hpp>
#include <scene/3d/components/PhMeshRendererComponent3d.hpp>
#include <scene/PhSceneMeta.hpp>
#include "PhBrowserPage.hpp"
#include "PhWebBrowserResource.hpp"

#include <cmath>

namespace {

std::shared_ptr<PhWebBrowserResource>
pageOf(const PhRef<PhTextureResource> &texture) {
  const auto *media =
      dynamic_cast<const PhMediaTextureResource *>(texture.get());
  return media ? std::dynamic_pointer_cast<PhWebBrowserResource>(
                     media->source().shared())
               : nullptr;
}

} // namespace

PhWebBrowserInputComponent3d::PhWebBrowserInputComponent3d() = default;
PhWebBrowserInputComponent3d::~PhWebBrowserInputComponent3d() = default;

PhRef<PhWebBrowserResource> PhWebBrowserInputComponent3d::page() const {
  return _page.shared();
}
void PhWebBrowserInputComponent3d::setPage(PhRef<PhWebBrowserResource> page) {
  if (_page.shared() == page.shared())
    return;
  _page = page.shared();
  notifyPropertyChanged("page");
}

PhWebBrowserInputComponent3d::Shown
PhWebBrowserInputComponent3d::shown() const {
  Shown found;
  const auto *on = node();
  if (!on)
    return found;
  const auto chosen = _page.shared();
  const auto take = [&](std::shared_ptr<PhWebBrowserResource> page,
                        const PhUvPlacement &placement) {
    if (!page || (chosen && page != chosen))
      return false;
    found = {std::move(page), placement};
    return true;
  };
  const PhUvPlacement whole;
  if (const auto *player = on->getEnabledComponent<PhMediaPlayerComponent3d>();
      player && take(std::dynamic_pointer_cast<PhWebBrowserResource>(
                         player->source().shared()),
                     whole))
    return found;
  if (const auto *renderer =
          on->getEnabledComponent<PhMeshRendererComponent3d>())
    for (const auto &material : renderer->materials()) {
      if (const auto *pbr =
              dynamic_cast<const PhPbrMaterial3dResource *>(material.get())) {
        if (take(pageOf(pbr->baseColorMap()),
                 pbr->placementOf(PhPbrMap::BaseColor)) ||
            take(pageOf(pbr->emissionColorMap()),
                 pbr->placementOf(PhPbrMap::EmissionColor)))
          return found;
      } else if (const auto *lit =
                     dynamic_cast<const PhLitMaterial3dResource *>(
                         material.get())) {
        if (take(pageOf(lit->baseColorMap()), {lit->uvScale()}) ||
            take(pageOf(lit->emissionColorMap()), {lit->uvScale()}))
          return found;
      } else if (const auto *unlit =
                     dynamic_cast<const PhUnlitMaterial3dResource *>(
                         material.get())) {
        if (take(pageOf(unlit->baseColorMap()), whole))
          return found;
      }
    }
  // Shown in a way that is not known here, by a shader of its own: as it lies
  // on the mesh.
  return {chosen, whole};
}

PhTouch3d PhWebBrowserInputComponent3d::touch(const PhPictureRay3d &ray) const {
  // A mesh is there to be touched by itself.
  const auto *player =
      node() ? node()->getEnabledComponent<PhMediaPlayerComponent3d>()
             : nullptr;
  if (!player || !std::dynamic_pointer_cast<PhWebBrowserResource>(
                     player->source().shared()))
    return {};
  return player->touchPicture(ray);
}

std::optional<PhVector2f>
PhWebBrowserInputComponent3d::pictureAt(const PhPointerEvent3d &event,
                                        const Shown &shown) const {
  PhPictureRay3d ray;
  ray.origin = event.rayOrigin;
  ray.direction = event.rayDirection;
  PhTouch3d nearest;
  for (const auto *component : node()->allComponents())
    if (component && component->isEnabled())
      if (const PhTouch3d touch = component->touch(ray);
          touch.t >= 0.0f && (nearest.t < 0.0f || touch.t < nearest.t))
        nearest = touch;
  if (nearest.t < 0.0f)
    return std::nullopt;
  // Repeated where the material says so, and each of them is the page.
  const auto once = [](float at) {
    return at >= 0.0f && at <= 1.0f ? at : at - std::floor(at);
  };
  const PhVector2f at = shown.placement.at(nearest.uv);
  return PhVector2f{once(at.x()), once(at.y())};
}

void PhWebBrowserInputComponent3d::tell(PhBrowserHand::Phase phase,
                                        const PhPointerEvent3d &event) {
  using Phase = PhBrowserHand::Phase;
  const Shown now = shown();
  const auto page = now.page ? now.page->page() : nullptr;
  if (!page)
    return;
  PhBrowserHand::Pointer pointer;
  pointer.phase = phase;
  pointer.pointer = event.pointer;
  pointer.scroll = event.scroll;
  // Off the edge, or behind something else, what is dragged stays where it was
  // last.
  if (phase != Phase::Cancel)
    if (const auto at = pictureAt(event, now)) {
      _last = {at->x() * static_cast<float>(now.page->width()),
               at->y() * static_cast<float>(now.page->height())};
      pointer.onPicture = true;
    }
  if (phase == Phase::Move && !pointer.onPicture && _hand.holds(event.pointer))
    return;
  pointer.at = pointer.felt = _last;
  _hand.take(*page, pointer);
}

void PhWebBrowserInputComponent3d::onPointerDown(
    const PhPointerEvent3d &event) {
  PhComponent3d::onPointerDown(event);
  // What is pressed is this node and not one in it, and with the first button.
  if (event.button == 0 && event.part.get() == node())
    tell(PhBrowserHand::Phase::Press, event);
}

void PhWebBrowserInputComponent3d::onPointerUp(const PhPointerEvent3d &event) {
  PhComponent3d::onPointerUp(event);
  if (!_hand.holds(event.pointer))
    return;
  tell(PhBrowserHand::Phase::Release, event);
  // It had left while it held on (onPointerExit).
  if (!event.onSurface)
    tell(PhBrowserHand::Phase::Cancel, event);
}

void PhWebBrowserInputComponent3d::onPointerMove(
    const PhPointerEvent3d &event) {
  PhComponent3d::onPointerMove(event);
  if (_hand.holds(event.pointer) || event.part.get() == node())
    tell(PhBrowserHand::Phase::Move, event);
}

void PhWebBrowserInputComponent3d::onPointerExit(
    const PhPointerEvent3d &event) {
  PhComponent3d::onPointerExit(event);
  // One that holds on to something in it is still there for the page.
  if (!_hand.holds(event.pointer))
    tell(PhBrowserHand::Phase::Cancel, event);
}

void PhWebBrowserInputComponent3d::onPointerScroll(
    const PhPointerEvent3d &event) {
  PhComponent3d::onPointerScroll(event);
  if (event.part.get() == node())
    tell(PhBrowserHand::Phase::Scroll, event);
}

void PhWebBrowserInputComponent3d::onStop() {
  const auto page = shown().page;
  _hand.letGo(page ? page->page().get() : nullptr);
  PhComponent3d::onStop();
}

PH_REGISTRATION {
  using C = PhWebBrowserInputComponent3d;
  PhType<C>("WebBrowserInputComponent3d")
      .module("Browser")
      .constructor<>()
      .base<PhComponent3d>()
      .typeMeta(PhMeta::Label, "Web Browser Input")
      .typeMeta(PhMeta::NodePreset, "Web Browser")
      .typeMeta(PhMeta::PresetCategory, "3D")
      .typeMeta(PhMeta::PresetCompanions, "MediaPlayerComponent3d")
      .typeMeta(PhMeta::Unique)
      .typeMeta(PhMeta::Description,
                "Lets the web page this node shows be used on the show, with a "
                "mouse and with fingers. The page is the source of the Media "
                "Player beside it, or a texture of the mesh's material.")
      .property("page", &C::page, &C::setPage)
      .meta(PhMeta::Description,
            "The Web Browser asset. With none, the one the node shows.");
}
