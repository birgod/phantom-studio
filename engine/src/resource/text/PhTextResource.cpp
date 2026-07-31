#include "PhTextResource.hpp"

#include "PhAssetServer.hpp"
#include "PhFile.hpp"
#include "PhFilePath.hpp"
#include "PhReflection.hpp"
#include "PhTypeRegistry.hpp"
#include <PhLog.hpp>
#include <algorithm>
#include <cctype>
#include <stdexcept>
#include <typeinfo>

namespace {

std::string lowerExtension(const std::string &path) {
  std::string ext = PhFilePath::toUtf8(PhFilePath::resolve(path).extension());
  if (!ext.empty() && ext.front() == '.')
    ext.erase(ext.begin());
  std::ranges::transform(ext, ext.begin(),
                         [](unsigned char c) { return std::tolower(c); });
  return ext;
}

bool isInstanceDataPath(const std::string &path) {
  return lowerExtension(path) == "res";
}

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
  std::string text;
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

const std::string &PhTextResource::text() const { return _impl->text; }

void PhTextResource::setText(const std::string &text) {
  if (_impl->text == text)
    return;
  _impl->text = text;
  setSize(_impl->text.size());
  markDirty();
  notifyPropertyChanged("text");
  notifyPropertyChanged("empty");
  notifyPropertyChanged("lineCount");
}

bool PhTextResource::empty() const { return _impl->text.empty(); }

size_t PhTextResource::lineCount() const {
  if (_impl->text.empty())
    return 0;
  return static_cast<size_t>(std::ranges::count(_impl->text, '\n')) + 1;
}

void PhTextResource::sourceMoved(const std::string &newPath) {
  setSourcePath(newPath);
}

bool PhTextResource::loadSource(const std::string &path) {
  if (isInstanceDataPath(path)) {
    // The concrete type, not this one: a subclass's own properties (a script's
    // language) have to come back out of the .res too.
    return PhAssetServer::loadInstanceData(this, getTypeInfo(), path);
  }
  setSourcePath(path);
  onLoad();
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
  if (!file.write(_impl->text))
    return false;

  if (_impl->sourcePath != target)
    setSourcePath(target);
  clearDirty();
  return true;
}

void PhTextResource::onLoad() {
  if (_impl->sourcePath.empty() || isInstanceDataPath(_impl->sourcePath))
    return;

  std::string text;
  if (!readTextFile(_impl->sourcePath, text)) {
    // Said once, and the resource stays empty rather than half-loaded.
    PH_LOG_WARN("Could not read {}; the asset is empty until its file is back",
                _impl->sourcePath);
    text.clear();
  }
  _impl->text = std::move(text);
  setSize(_impl->text.size());
  notifyPropertyChanged("text");
  notifyPropertyChanged("empty");
  notifyPropertyChanged("lineCount");
}

void PhTextResource::onReload() {
  if (_impl->sourcePath.empty() || isInstanceDataPath(_impl->sourcePath))
    return;
  onLoad();
}

PH_REGISTRATION {
  PhType<PhTextResource>("TextResource")
      .module("Resource")
      .type_meta(PhMeta::Category, "Text")
      .constructor<>()
      .base_class<PhResource>()
      .type_meta(PhMeta::Extensions, "txt text md markdown log ini cfg csv")
      .type_meta(PhMeta::Creatable, true)
      // New Text Asset writes a real .txt, not a .res: text is meant to be
      // edited, and inherited by PhScriptResource so scripts get a real .py.
      .type_meta(PhMeta::CreatesSourceFile, true)
      .type_meta("editor", "text")
      .type_meta(PhMeta::AssetKind, "text")
      .type_meta(PhMeta::AssetIcon, "file-text")
      .type_meta(PhMeta::AssetColor, "#cccccc")
      .property("sourcePath", &PhTextResource::sourcePath,
                &PhTextResource::setSourcePath)
      .meta(PhMeta::Widget, "path")
      .meta(PhMeta::PathFilter,
            "Text (*.txt *.text *.md *.markdown *.log *.ini *.cfg "
            "*.csv)")
      .property("text", &PhTextResource::text, &PhTextResource::setText)
      .meta(PhMeta::Widget, "code")
      .readonly_property("empty", &PhTextResource::empty)
      .readonly_property("lineCount", &PhTextResource::lineCount)
      .method("saveSource", &PhTextResource::saveSource)
      .params({"path"})
      .defaults({std::string()});
}
