#include "resource/script/PhScriptResource.hpp"

#include "PhEngine.hpp"
#include "asset/PhAssetMeta.hpp"
#include "reflection/PhReflection.hpp"
#include "scripting/PhScriptingServer.hpp"

struct PhScriptResource::Impl {
  std::string language;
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
  markDirty();
  notifyPropertyChanged("language");
}

// Only ever an upgrade: a path nothing claims leaves the language alone. It
// would otherwise wipe a restored or hand-picked language, since deserializing
// sets the properties in whatever order the archive lists them.
void PhScriptResource::setSourcePath(const std::string &path) {
  PhTextResource::setSourcePath(path);
  const std::string inferred = inferLanguageForPath(sourcePath());
  if (!inferred.empty())
    setLanguage(inferred);
}

PhScriptResult PhScriptResource::run() const { return runWithContext({}); }

PhScriptResult
PhScriptResource::runWithContext(const PhScriptContext &context) const {
  auto *server = PhEngine::instance().findSubsystem<PhScriptingServer>();
  if (!server)
    return PhScriptResult::fail("PhScriptingServer is not available");
  if (_impl->language.empty())
    return PhScriptResult::fail("No scripting language set");
  if (text().empty())
    return PhScriptResult::fail("No script set");
  return server->runStringWithContext(text(), _impl->language, context);
}

PhScriptCompletionResult PhScriptResource::complete(int64_t cursor) const {
  auto *server = PhEngine::instance().findSubsystem<PhScriptingServer>();
  if (!server)
    return PhScriptCompletionResult::fail("PhScriptingServer is not available");
  if (_impl->language.empty())
    return PhScriptCompletionResult::fail("No scripting language set");
  return server->complete(text(), _impl->language, cursor);
}

// The registered languages own the extension mapping; this resource must not
// keep a second table that drifts from what the engine can actually run.
std::string PhScriptResource::inferLanguageForPath(const std::string &path) {
  if (auto *server = PhEngine::instance().findSubsystem<PhScriptingServer>())
    return server->getLanguageForPath(path);
  return {};
}

std::string PhScriptResource::languageOptions() const {
  std::string joined;
  if (auto *server = PhEngine::instance().findSubsystem<PhScriptingServer>())
    for (const std::string &name : server->registeredLanguages()) {
      if (!joined.empty())
        joined += '\n';
      joined += name;
    }
  return joined;
}

PH_REGISTRATION {
  PhType<PhScriptResource>("ScriptResource")
      .module("Resource")
      .typeMeta(PhMeta::Category, "Script")
      .constructor<>()
      .base<PhTextResource>()
      // Only what a shipped language can actually run. A language plugin adds
      // its own extensions here when it registers, so this never claims a
      // format the engine cannot execute.
      .typeMeta(PhMeta::Extensions, "py pyw")
      // A language opens it, and what it imports, by its path.
      .typeMeta(PhMeta::PacksSource, false)
      .typeMeta(PhMeta::Creatable)
      .typeMeta(PhMeta::AssetEditor, "script")
      .typeMeta(PhMeta::AssetKind, "script")
      .typeMeta(PhMeta::AssetIcon, "terminal-2")
      .typeMeta(PhMeta::AssetColor, "#9cdcfe")
      // Redeclared so the file picker offers scripts rather than the base
      // text formats; own properties win the lookup, so this is the one the
      // editor sees.
      .property("sourcePath", &PhScriptResource::sourcePath,
                &PhScriptResource::setSourcePath)
      .meta(PhMeta::Widget, "path")
      // Replaced at runtime with whatever the registered languages claim
      // (refreshScriptAssetExtensions); this is only what stands before any
      // language plugin has loaded.
      .meta(PhMeta::PathFilter, "Scripts (*.py *.pyw)")
      // Chosen from what the build can run, not typed: a language nothing
      // registers is a script that never loads, and the row said nothing about
      // which words were allowed. Set from the file's extension when there is a
      // file (inferLanguageForPath); this is for the rest.
      .property("language", &PhScriptResource::language,
                &PhScriptResource::setLanguage)
      .meta(PhMeta::OptionsMethod, "languageOptions")
      .method("languageOptions", &PhScriptResource::languageOptions)
      .method("run", &PhScriptResource::run)
      .method("runWithContext", &PhScriptResource::runWithContext)
      .params({"context"})
      .method("complete", &PhScriptResource::complete)
      .params({"cursor"})
      .defaults({-1})
      .staticMethod("inferLanguageForPath",
                    &PhScriptResource::inferLanguageForPath)
      .params({"path"});
}
