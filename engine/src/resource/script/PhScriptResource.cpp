#include "PhScriptResource.hpp"
#include "PhAssetServer.hpp"
#include "PhEngine.hpp"
#include "PhFile.hpp"
#include "PhFilePath.hpp"
#include "PhReflection.hpp"
#include "PhScriptingServer.hpp"
#include "PhTypeRegistry.hpp"
#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <unordered_map>

namespace fs = std::filesystem;

namespace {

std::string lowerExtension(const std::string &path) {
  std::string ext = PhFilePath::toUtf8(PhFilePath::resolve(path).extension());
  if (!ext.empty() && ext.front() == '.')
    ext.erase(ext.begin());
  std::ranges::transform(ext, ext.begin(),
                         [](unsigned char c) { return std::tolower(c); });
  return ext;
}

std::string readTextFile(const std::string &path) {
  std::ifstream file(PhFilePath::resolve(path), std::ios::binary);
  if (!file.is_open())
    throw std::runtime_error("Failed to open script file: " + path);

  std::ostringstream buffer;
  buffer << file.rdbuf();
  return buffer.str();
}

bool isInstanceDataPath(const std::string &path) {
  return lowerExtension(path) == "res";
}

} // namespace

struct PhScriptResource::Impl {
  std::string language = "python";
  std::string sourcePath;
  std::string code;
};

PhScriptResource::PhScriptResource() : _impl(std::make_unique<Impl>()) {}

PhScriptResource::~PhScriptResource() = default;

const std::string &PhScriptResource::language() const {
  return _impl->language;
}

void PhScriptResource::setLanguage(const std::string &language) {
  if (_impl->language == language)
    return;
  _impl->language = language;
  notifyPropertyChanged("language");
}

const std::string &PhScriptResource::sourcePath() const {
  return _impl->sourcePath;
}

void PhScriptResource::setSourcePath(const std::string &path) {
  const std::string shortened = PhFilePath::shorten(path);
  if (_impl->sourcePath == shortened)
    return;
  _impl->sourcePath = shortened;
  const std::string inferred = inferLanguageForPath(_impl->sourcePath);
  if (!inferred.empty())
    _impl->language = inferred;
  markDirty();
  notifyPropertyChanged("sourcePath");
  notifyPropertyChanged("language");
}

const std::string &PhScriptResource::code() const { return _impl->code; }

void PhScriptResource::setCode(const std::string &code) {
  if (_impl->code == code)
    return;
  _impl->code = code;
  setSize(_impl->code.size());
  markDirty();
  notifyPropertyChanged("code");
  notifyPropertyChanged("empty");
}

bool PhScriptResource::empty() const { return _impl->code.empty(); }

bool PhScriptResource::loadSource(const std::string &path) {
  if (isInstanceDataPath(path)) {
    return PhAssetServer::loadInstanceData(
        this, PhTypeRegistry::getType<PhScriptResource>(), path);
  }
  setSourcePath(path);
  try {
    onLoad();
  } catch (...) {
    return false;
  }
  return true;
}

bool PhScriptResource::saveSource(const std::string &path) {
  const std::string target = path.empty() ? _impl->sourcePath : path;
  if (target.empty())
    return false;

  PhFile file(target);
  if (!file.open(PhFile::WriteOnly | PhFile::Truncate | PhFile::Text))
    return false;
  if (!file.write(_impl->code))
    return false;

  if (_impl->sourcePath != target)
    setSourcePath(target);
  clearDirty();
  return true;
}

PhScriptResult PhScriptResource::run() const { return runWithContext({}); }

PhScriptResult
PhScriptResource::runWithContext(const PhScriptContext &context) const {
  auto *server = PhEngine::getInstance().getSubsystem<PhScriptingServer>();
  if (!server)
    return PhScriptResult::fail("PhScriptingServer is not available");
  if (_impl->language.empty())
    return PhScriptResult::fail("No scripting language set");
  if (_impl->code.empty())
    return PhScriptResult::fail("No script set");
  return server->runStringWithContext(_impl->code, _impl->language, context);
}

PhScriptCompletionResult PhScriptResource::complete(int64_t cursor) const {
  auto *server = PhEngine::getInstance().getSubsystem<PhScriptingServer>();
  if (!server)
    return PhScriptCompletionResult::fail("PhScriptingServer is not available");
  if (_impl->language.empty())
    return PhScriptCompletionResult::fail("No scripting language set");
  return server->complete(_impl->code, _impl->language, cursor);
}

std::string PhScriptResource::inferLanguageForPath(const std::string &path) {
  if (auto *server =
          PhEngine::getInstance().getSubsystem<PhScriptingServer>()) {
    const std::string language = server->getLanguageForPath(path);
    if (!language.empty())
      return language;
  }

  static const std::unordered_map<std::string, std::string> languages = {
      {"py", "python"},      {"pyw", "python"},
      {"js", "javascript"},  {"mjs", "javascript"},
      {"lua", "lua"},        {"rb", "ruby"},
      {"pl", "perl"},        {"sh", "bash"},
      {"ps1", "powershell"}, {"r", "r"},
      {"jl", "julia"},       {"phantomscript", "phantomscript"},
  };

  auto it = languages.find(lowerExtension(path));
  return it != languages.end() ? it->second : std::string();
}

void PhScriptResource::onLoad() {
  if (_impl->sourcePath.empty() || isInstanceDataPath(_impl->sourcePath))
    return;
  _impl->code = readTextFile(_impl->sourcePath);
  setSize(_impl->code.size());
  notifyPropertyChanged("code");
  notifyPropertyChanged("empty");
}

void PhScriptResource::onReload() {
  if (_impl->sourcePath.empty() || isInstanceDataPath(_impl->sourcePath))
    return;
  onLoad();
}

PH_REGISTRATION {
  PhType<PhScriptResource>("PhScriptResource")
      .module("Phantom.Resource")
      .type_meta(PhMeta::Category, "Script")
      .constructor<>()
      .base_class<PhResource>()
      .type_meta(PhMeta::Extensions, "py pyw js mjs lua rb pl sh ps1 r jl")
      .type_meta(PhMeta::Creatable, true)
      .type_meta(PhMeta::AssetKind, "script")
      .type_meta(PhMeta::AssetIcon, "terminal-2")
      .type_meta(PhMeta::AssetColor, "#9cdcfe")
      .property("language", &PhScriptResource::language,
                &PhScriptResource::setLanguage)
      .property("sourcePath", &PhScriptResource::sourcePath,
                &PhScriptResource::setSourcePath)
      .property_meta(PhMeta::Widget, "path")
      .property_meta(PhMeta::PathFilter,
                     "Scripts (*.py *.pyw *.js *.mjs *.lua *.rb *.pl *.sh "
                     "*.ps1 *.r *.jl)")
      .property("code", &PhScriptResource::code, &PhScriptResource::setCode)
      .property_meta(PhMeta::Widget, "code")
      .readonly_property("empty", &PhScriptResource::empty)
      .method("saveSource", &PhScriptResource::saveSource)
      .parameter_names({"path"})
      .defaults({std::string()})
      .method("run", &PhScriptResource::run)
      .method("runWithContext", &PhScriptResource::runWithContext)
      .parameter_names({"context"})
      .method("complete", &PhScriptResource::complete)
      .parameter_names({"cursor"})
      .defaults({-1})
      .static_method("inferLanguageForPath",
                     &PhScriptResource::inferLanguageForPath)
      .parameter_names({"path"});
}
