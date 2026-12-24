#include "resource/text/PhTextResource.hpp"

#include "asset/PhAssetMeta.hpp"
#include "core/PhSnapshot.hpp"
#include "os/PhFile.hpp"
#include "os/PhFilePath.hpp"
#include "reflection/PhReflection.hpp"
#include <core/PhLog.hpp>

#include <algorithm>
#include <stdexcept>
#include <typeinfo>

namespace {

// False when the file is not there to read.
//
// Not an exception: an asset whose file has been deleted or moved is an
// ordinary thing to meet -- the editor lists it, something asks it to load, and
// the answer is "there is nothing here". Throwing from a load makes that
// answer terminate the process, because the paths that ask are not the ones
// that could do anything about it.
bool readTextFile(const std::string &path, std::string &out) {
  PhFile file(path);
  if (!file.open(PhFile::ReadOnly | PhFile::Text))
    return false;
  out = file.readAll();
  return true;
}

} // namespace

struct PhTextResource::Impl {
  std::string sourcePath;
  // The file the text was last read from: an edit reads again only when the
  // path moved off it.
  std::string readPath;
  PhSnapshot<std::string> text{std::make_shared<const std::string>()};
};

PhTextResource::PhTextResource() : _impl(std::make_unique<Impl>()) {}

PhTextResource::~PhTextResource() = default;

const std::string &PhTextResource::sourcePath() const {
  return _impl->sourcePath;
}

void PhTextResource::setSourcePath(const std::string &path) {
  const std::string shortened = PhFilePath::shorten(path);
  if (_impl->sourcePath == shortened)
    return;
  _impl->sourcePath = shortened;
  markDirty();
  notifyPropertyChanged("sourcePath");
}

std::string PhTextResource::text() const { return *_impl->text.get(); }

void PhTextResource::setText(const std::string &text) {
  if (*_impl->text.get() == text)
    return;
  _impl->text.set(std::make_shared<const std::string>(text));
  markDirty();
  notifyPropertyChanged("text");
  notifyPropertyChanged("empty");
  notifyPropertyChanged("lineCount");
}

size_t PhTextResource::contentBytes() const {
  return _impl->text.get()->size();
}

bool PhTextResource::empty() const { return _impl->text.get()->empty(); }

size_t PhTextResource::lineCount() const {
  const auto text = _impl->text.get();
  if (text->empty())
    return 0;
  return static_cast<size_t>(std::ranges::count(*text, '\n')) + 1;
}

void PhTextResource::sourceMoved(const std::string &newPath) {
  setSourcePath(newPath);
}

bool PhTextResource::loadSource(const std::string &path) {
  setSourcePath(path);
  onLoad();
  clearDirty();
  // The path is what this resource is now, whether or not a file answered: a
  // script whose file is missing still belongs to its asset, and putting the
  // file back is all it takes.
  return true;
}

bool PhTextResource::saveSource(const std::string &path) {
  const std::string target = path.empty() ? _impl->sourcePath : path;
  if (target.empty())
    return false;

  PhFile file(target);
  if (!file.open(PhFile::WriteOnly | PhFile::Truncate | PhFile::Text))
    return false;
  if (!file.write(*_impl->text.get()))
    return false;

  if (_impl->sourcePath != target)
    setSourcePath(target);
  clearDirty();
  return true;
}

void PhTextResource::onLoad() {
  if (_impl->sourcePath.empty())
    return;
  _impl->readPath = _impl->sourcePath;

  std::string text;
  if (!readTextFile(_impl->sourcePath, text)) {
    // Said once, and the resource stays empty rather than half-loaded.
    PH_LOG_WARN("Could not read {}; the asset is empty until its file is back",
                _impl->sourcePath);
    text.clear();
  }
  _impl->text.set(std::make_shared<const std::string>(std::move(text)));
  notifyPropertyChanged("text");
  notifyPropertyChanged("empty");
  notifyPropertyChanged("lineCount");
}

void PhTextResource::onReload() {
  if (_impl->sourcePath.empty())
    return;
  onLoad();
}

void PhTextResource::onEdited() {
  if (_impl->sourcePath != _impl->readPath)
    onLoad();
}

PH_REGISTRATION {
  PhType<PhTextResource>("TextResource")
      .module("Resource")
      .typeMeta(PhMeta::Category, "Text")
      .constructor<>()
      .base<PhResource>()
      .typeMeta(PhMeta::Extensions, "txt text md markdown log ini cfg csv")
      .typeMeta(PhMeta::PacksSource, true)
      .typeMeta(PhMeta::Creatable)
      // New Text Asset writes a real .txt, not a .res: text is meant to be
      // edited, and inherited by PhScriptResource so scripts get a real .py.
      .typeMeta(PhMeta::CreatesSourceFile)
      .typeMeta(PhMeta::AssetEditor, "text")
      .typeMeta(PhMeta::AssetKind, "text")
      .typeMeta(PhMeta::AssetIcon, "file-text")
      .typeMeta(PhMeta::AssetColor, "#cccccc")
      .property("sourcePath", &PhTextResource::sourcePath,
                &PhTextResource::setSourcePath)
      .meta(PhMeta::Widget, "path")
      .meta(PhMeta::PathFilter,
            "Text (*.txt *.text *.md *.markdown *.log *.ini *.cfg "
            "*.csv)")
      .property("text", &PhTextResource::text, &PhTextResource::setText)
      .meta(PhMeta::Widget, "code")
      .readOnlyProperty("empty", &PhTextResource::empty)
      .readOnlyProperty("lineCount", &PhTextResource::lineCount)
      .method("saveSource", &PhTextResource::saveSource)
      .params({"path"})
      .defaults({std::string()});
}
