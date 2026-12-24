#pragma once

#include <core/PhRef.hpp>
#include <scene/composite/PhLayerComponent.hpp>

#include <memory>
#include <string>

class PhBrowserPage;
class PhWebBrowserResource;

/**
 * @brief Lets a hand at an output window use the web page a layer shows
 *
 * Beside what shows the page, a Media Player: a mouse, fingers and what is
 * typed go to the page, where they are on its picture. The keyboard is the
 * page's only while one of its fields has the focus; the keys of a graph stay
 * the graph's otherwise.
 */
class PhWebBrowserInputLayerComponent : public PhLayerComponent {
public:
  PhWebBrowserInputLayerComponent();
  ~PhWebBrowserInputLayerComponent() override;

  // With none, the one the layer shows.
  PhRef<PhWebBrowserResource> page() const;
  void setPage(PhRef<PhWebBrowserResource> page);

  bool takesPointer() const override;
  bool takesHover() const override { return true; }
  void onPointer(const PhLayerPointer &pointer) override;

  bool takesText() const override { return true; }
  void beginTyping(std::shared_ptr<PhTextSession> session) override;
  void onTextInput(const PhTextInput &input) override;
  void endTyping(const std::shared_ptr<PhTextSession> &session) override;

  void onUpdateContent() override;
  void onStop() override;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

  std::shared_ptr<PhWebBrowserResource> shown() const;
  std::shared_ptr<PhBrowserPage> open() const;
};
