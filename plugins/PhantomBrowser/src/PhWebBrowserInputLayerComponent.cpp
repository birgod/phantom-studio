#include "PhWebBrowserInputLayerComponent.hpp"

#include <input/PhTextInput.hpp>
#include <reflection/PhReflection.hpp>
#include <resource/texture/PhMediaTextureResource.hpp>
#include <scene/PhPointerRouting.hpp>
#include <scene/PhSceneMeta.hpp>
#include <scene/composite/PhLayer.hpp>
#include <scene/composite/components/PhMediaPlayerLayerComponent.hpp>
#include <scene/composite/components/PhTextureProvider2d.hpp>
#include <serialization/PhArchive.hpp>
#include "PhBrowserHand.hpp"
#include "PhBrowserPage.hpp"
#include "PhWebBrowserResource.hpp"

#include <algorithm>
#include <chrono>

namespace {

using Clock = std::chrono::steady_clock;

// How long the keyboard stays the page's without a field to type in: between
// one field and the next there is none for a moment, nor is there just after
// the press that is to give one the focus.
constexpr auto kNoField = std::chrono::milliseconds(600);

const char *keyOf(PhTextInput::Kind kind) {
  using Kind = PhTextInput::Kind;
  switch (kind) {
  case Kind::Left:
    return "left";
  case Kind::Right:
    return "right";
  case Kind::Up:
    return "up";
  case Kind::Down:
    return "down";
  case Kind::Start:
    return "home";
  case Kind::End:
    return "end";
  case Kind::Erase:
    return "erase";
  case Kind::EraseForward:
    return "delete";
  case Kind::Accept:
    return "enter";
  case Kind::Cancel:
    return "escape";
  case Kind::Next:
    return "tab";
  case Kind::Insert:
  case Kind::Compose:
  case Kind::SelectAll:
  case Kind::Copy:
  case Kind::Cut:
    break;
  }
  return nullptr;
}

PhArchive command(const char *what) {
  return PhArchive::object({{"do", what}});
}

} // namespace

struct PhWebBrowserInputLayerComponent::Impl {
  PhRef<PhWebBrowserResource> page;

  PhBrowserHand hand;

  std::shared_ptr<PhTextSession> session;
  Clock::time_point fieldAt{}; // when there was one last
};

PhWebBrowserInputLayerComponent::PhWebBrowserInputLayerComponent()
    : _impl(std::make_unique<Impl>()) {}
PhWebBrowserInputLayerComponent::~PhWebBrowserInputLayerComponent() = default;

PhRef<PhWebBrowserResource> PhWebBrowserInputLayerComponent::page() const {
  return _impl->page.shared();
}
void PhWebBrowserInputLayerComponent::setPage(
    PhRef<PhWebBrowserResource> page) {
  if (_impl->page.shared() == page.shared())
    return;
  _impl->page = page.shared();
  notifyPropertyChanged("page");
}

std::shared_ptr<PhWebBrowserResource>
PhWebBrowserInputLayerComponent::shown() const {
  if (auto page = _impl->page.shared())
    return page;
  const auto *node = layer();
  if (!node)
    return nullptr;
  if (const auto *player =
          node->getEnabledComponent<PhMediaPlayerLayerComponent>())
    if (auto page = std::dynamic_pointer_cast<PhWebBrowserResource>(
            player->source().shared()))
      return page;
  for (auto *component : node->allComponents())
    if (const auto *provider = dynamic_cast<PhTextureProvider2d *>(component);
        provider && component->isEnabled())
      if (const auto *texture = dynamic_cast<const PhMediaTextureResource *>(
              provider->providedTexture()))
        if (auto page = std::dynamic_pointer_cast<PhWebBrowserResource>(
                texture->source().shared()))
          return page;
  return nullptr;
}

std::shared_ptr<PhBrowserPage> PhWebBrowserInputLayerComponent::open() const {
  const auto asset = shown();
  return asset ? asset->page() : nullptr;
}

bool PhWebBrowserInputLayerComponent::takesPointer() const {
  return shown() != nullptr;
}

void PhWebBrowserInputLayerComponent::onPointer(const PhLayerPointer &pointer) {
  const auto asset = shown();
  const auto page = asset ? asset->page() : nullptr;
  if (!page)
    return;

  // Where on the page's picture, as the layer draws it.
  PhPointerPicture picture;
  if (const auto *node = layer())
    for (auto *component : node->allComponents())
      if (const auto *provider = dynamic_cast<PhTextureProvider2d *>(component);
          provider && component->isEnabled())
        picture = {provider->contentRect(), provider->sourceRect(),
                   provider->flipHorizontal(), provider->flipVertical()};
  const PhVector2f uv{pointer.at.x() / pointer.size.x(),
                      pointer.at.y() / pointer.size.y()};
  const PhVector2f at = picture.layerToTexture().apply(uv.x(), uv.y());
  PhBrowserHand::Pointer told;
  told.phase = pointer.phase;
  told.pointer = pointer.pointer;
  told.at = {at.x() * static_cast<float>(asset->width()),
             at.y() * static_cast<float>(asset->height())};
  told.onPicture = picture.shows(uv);
  told.felt = pointer.at;
  told.scroll = pointer.scroll;
  const bool wasPressed = _impl->hand.isPressed();
  _impl->hand.take(*page, told);
  if (wasPressed || _impl->hand.isPressed())
    _impl->fieldAt = Clock::now();
}

// ── What is typed ───────────────────────────────────────────────────────────

void PhWebBrowserInputLayerComponent::beginTyping(
    std::shared_ptr<PhTextSession> session) {
  if (_impl->session)
    _impl->session->end();
  _impl->session = std::move(session);
  _impl->fieldAt = Clock::now();
  // Beside where it was pressed, until the page knows better.
  if (const auto *node = layer();
      node && node->size().x() > 0.0f && node->size().y() > 0.0f)
    _impl->session->tell({_impl->hand.pressedAt().x() / node->size().x(),
                          _impl->hand.pressedAt().y() / node->size().y(), 0.0f,
                          std::min(1.0f, 24.0f / node->size().y())});
}

void PhWebBrowserInputLayerComponent::endTyping(
    const std::shared_ptr<PhTextSession> &session) {
  if (!_impl->session || _impl->session != session)
    return;
  _impl->session->end();
  _impl->session.reset();
  if (const auto page = open()) {
    PhArchive told = command("focus");
    told["on"] = false;
    page->input(std::move(told));
  }
}

void PhWebBrowserInputLayerComponent::onTextInput(const PhTextInput &input) {
  using Kind = PhTextInput::Kind;
  const auto page = open();
  if (!page || !_impl->session)
    return;
  if (input.kind == Kind::Insert) {
    if (input.text.empty())
      return;
    PhArchive told = command("text");
    told["text"] = input.text;
    page->input(std::move(told));
  } else if (input.kind == Kind::Compose) {
    PhArchive told = command("compose");
    told["text"] = input.text;
    told["cursor"] = input.cursor;
    page->input(std::move(told));
  } else if (input.kind == Kind::SelectAll) {
    page->input(command("select"));
  } else if (input.kind == Kind::Copy || input.kind == Kind::Cut) {
    if (std::string selected = page->typing().selected; !selected.empty()) {
      _impl->session->copy(std::move(selected));
      if (input.kind == Kind::Cut)
        page->input(command("cut"));
    }
  } else if (const char *key = keyOf(input.kind)) {
    PhArchive told = command("key");
    told["key"] = key;
    told["select"] = input.select;
    told["word"] = input.word;
    page->input(std::move(told));
    // The way out of the page, as it is out of any field.
    if (input.kind == Kind::Cancel)
      endTyping(std::shared_ptr<PhTextSession>(_impl->session));
  }
}

void PhWebBrowserInputLayerComponent::onUpdateContent() {
  if (!_impl->session)
    return;
  const auto asset = shown();
  const auto page = asset ? asset->page() : nullptr;
  const auto now = Clock::now();
  const auto typing = page ? page->typing() : PhBrowserPage::Typing{};
  if (typing.wanted || _impl->hand.isPressed())
    _impl->fieldAt = now;
  if (now - _impl->fieldAt > kNoField) {
    endTyping(std::shared_ptr<PhTextSession>(_impl->session));
    return;
  }
  if (typing.caret.height() > 0.0f) {
    // Back from the picture to the layer; the letterbox is all there is to it.
    PhRectf content{0.0f, 0.0f, 1.0f, 1.0f};
    PhRectf source = content;
    for (auto *component : layer()->allComponents())
      if (const auto *provider = dynamic_cast<PhTextureProvider2d *>(component);
          provider && component->isEnabled()) {
        content = provider->contentRect();
        source = provider->sourceRect();
      }
    const auto back = [](float at, float from, float span, float to,
                         float size) {
      return span > 0.0f ? to + (at - from) / span * size : to;
    };
    const auto width = static_cast<float>(asset->width());
    const auto height = static_cast<float>(asset->height());
    const float left = back(typing.caret.x() / width, source.x(),
                            source.width(), content.x(), content.width());
    const float top = back(typing.caret.y() / height, source.y(),
                           source.height(), content.y(), content.height());
    _impl->session->tell({left, top, typing.caret.width() / width,
                          typing.caret.height() / height});
  }
}

void PhWebBrowserInputLayerComponent::onStop() {
  _impl->hand.letGo(open().get());
  if (_impl->session)
    endTyping(std::shared_ptr<PhTextSession>(_impl->session));
  PhLayerComponent::onStop();
}

PH_REGISTRATION {
  using C = PhWebBrowserInputLayerComponent;
  PhType<C>("WebBrowserInputLayerComponent")
      .module("Browser")
      .constructor<>()
      .base<PhLayerComponent>()
      .typeMeta(PhMeta::Label, "Web Browser Input")
      .typeMeta(PhMeta::NodePreset, "Web Browser")
      .typeMeta(PhMeta::PresetCategory, "Control")
      .typeMeta(PhMeta::PresetCompanions,
                "MediaPlayerLayerComponent RendererLayerComponent")
      .typeMeta(PhMeta::Unique)
      .typeMeta(PhMeta::Description,
                "Lets the web page this layer shows be used at an output "
                "window: with a mouse, with fingers, and with a keyboard while "
                "one of its fields has the focus. The page is the source of "
                "the Media Player beside it.")
      .property("page", &C::page, &C::setPage)
      .meta(PhMeta::Description,
            "The Web Browser asset. With none, the one the layer shows.");
}
