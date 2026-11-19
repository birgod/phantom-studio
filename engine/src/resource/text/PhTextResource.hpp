#pragma once

#include "reflection/PhApi.hpp"
#include "resource/PhResource.hpp"

#include <cstddef>
#include <memory>
#include <string>

class PH_API PhTextResource : public PhResource {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhTextResource();
  ~PhTextResource() override;

  PhTextResource(const PhTextResource &) = delete;
  PhTextResource &operator=(const PhTextResource &) = delete;
  PhTextResource(PhTextResource &&) = delete;
  PhTextResource &operator=(PhTextResource &&) = delete;

  const std::string &sourcePath() const;
  // Virtual so a subclass can react to the file it is now backed by
  // (PhScriptResource infers its language from the extension).
  virtual void setSourcePath(const std::string &path);

  // A copy: the text is replaced whole (an edit, a reload) while a scene's
  // thread may be reading it to compile.
  std::string text() const;
  // Kept while the resource lives: what is typed into it may not be saved.
  size_t contentBytes() const override;
  void setText(const std::string &text);

  bool empty() const;
  size_t lineCount() const;

  bool loadSource(const std::string &path) override;
  // A rename moves the file, not its contents: the path follows, the text and
  // any unsaved edits in it stay exactly as they are.
  void sourceMoved(const std::string &newPath) override;
  bool saveSource(const std::string &path = std::string());

protected:
  void onLoad() override;
  void onReload() override;
  void onEdited() override;
};
