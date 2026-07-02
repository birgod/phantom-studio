#include "PhScriptResource.hpp"
#include "PhFilePath.hpp"
#include "PhReflection.hpp"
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
  if (_impl->sourcePath == path)
    return;
  _impl->sourcePath = path;
  const std::string inferred = inferLanguageForPath(path);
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
}

bool PhScriptResource::empty() const { return _impl->code.empty(); }

bool PhScriptResource::loadSource(const std::string &path) {
  setSourcePath(path);
  return true;
}

std::string PhScriptResource::inferLanguageForPath(const std::string &path) {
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
  if (_impl->sourcePath.empty())
    return;
  _impl->code = readTextFile(_impl->sourcePath);
  setSize(_impl->code.size());
}

void PhScriptResource::onReload() {
  if (_impl->sourcePath.empty())
    return;
  onLoad();
}

PH_REGISTRATION {
  PhType<PhScriptResource>("PhScriptResource")
      .constructor<>()
      .base_class<PhResource>()
      .type_meta("extensions", "py pyw js mjs lua rb pl sh ps1 r jl")
      .property("language", &PhScriptResource::language,
                &PhScriptResource::setLanguage)
      .property("sourcePath", &PhScriptResource::sourcePath,
                &PhScriptResource::setSourcePath)
      .property_meta("widget", "path")
      .property_meta("pathFilter",
                     "Scripts (*.py *.pyw *.js *.mjs *.lua *.rb *.pl *.sh "
                     "*.ps1 *.r *.jl)")
      .property("code", &PhScriptResource::code, &PhScriptResource::setCode)
      .property_meta("widget", "code")
      .readonly_property("empty", &PhScriptResource::empty);
}
