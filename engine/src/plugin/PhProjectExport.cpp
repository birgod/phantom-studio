#include "plugin/PhProjectExport.hpp"

#include "PhEngine.hpp"
#include "asset/PhAssetCredits.hpp"
#include "asset/PhAssetMeta.hpp"
#include "asset/PhAssetServer.hpp"
#include "audio/device/PhAudioSettings.hpp"
#include "codec/PhCodecs.hpp"
#include "core/PhActivity.hpp"
#include "core/PhLog.hpp"
#include "core/PhObjectMeta.hpp"
#include "core/PhProvided.hpp"
#include "core/PhString.hpp"
#include "ml/PhMlBackend.hpp"
#include "os/PhFile.hpp"
#include "os/PhFilePath.hpp"
#include "os/PhProcess.hpp"
#include "output/PhOutputBindings.hpp"
#include "plugin/PhInstaller.hpp"
#include "plugin/PhLinuxArchive.hpp"
#include "plugin/PhMacApplication.hpp"
#include "plugin/PhPluginManifest.hpp"
#include "plugin/PhPluginServer.hpp"
#include "plugin/PhPluginSettings.hpp"
#include "plugin/PhProjectPack.hpp"
#include "reflection/PhReflection.hpp"
#include "reflection/PhTypeInfo.hpp"
#include "render/PhColorLut.hpp"
#include "render/PhPointCode.hpp"
#include "resource/graph/PhCompiledGraphResource.hpp"
#include "scene/PhLaunchSettings.hpp"
#include "scene/PhSceneServer.hpp"
#include "scripting/PhScriptingServer.hpp"
#include "serialization/PhArchiveFile.hpp"
#include "settings/PhSettingsMeta.hpp"
#include "settings/PhSettingsServer.hpp"
#include "PhProject.hpp"

#include <algorithm>
#include <chrono>
#include <format>
#include <fstream>
#include <iterator>
#include <map>
#include <optional>
#include <set>
#include <sstream>

#include <toml++/toml.hpp>

namespace fs = std::filesystem;

namespace {

// Reasons kept per plugin: enough to see why, not the whole project.
constexpr size_t kReasonsShown = 4;

// For every shader graph of a project to compile: tens of milliseconds each,
// unless something is stuck.
constexpr std::chrono::seconds kShaderTimeout{60};

// The report's own file. This one or an application's (PhExportedApp::kFile)
// marks a folder as an earlier export that may be replaced.
constexpr const char *kReportFile = "export.toml";

// The runtime's program, without the .exe it has on Windows.
constexpr const char *kRuntimeProgram = "PhantomRuntime";

// What the engine's build lists as the runtime's own files, relative to the
// application directory (runtime/CMakeLists.txt writes it).
constexpr const char *kRuntimeFiles = "exe://runtime.files";

// The files a project is made of that hold types and provider names.
bool isArchiveFile(const fs::path &path) {
  const auto ext = path.extension();
  return ext == ".asset" || ext == ".res" || ext == ".scene" ||
         ext == ".prefab";
}

std::optional<PhArchive> readArchive(const fs::path &path) {
  const std::string file = PhFilePath::toUtf8(path);
  // Scenes are YAML or TOML by kind and say neither in their name.
  if (auto toml = PhArchiveFile::read(file, PhArchive::Format::TOML))
    return toml;
  return PhArchiveFile::read(file, PhArchive::Format::YAML);
}

std::string extensionOf(const fs::path &path) {
  std::string ext = PhFilePath::toUtf8(path.extension());
  if (!ext.empty() && ext.front() == '.')
    ext.erase(0, 1);
  std::ranges::transform(ext, ext.begin(), [](unsigned char c) {
    return PhString::toAsciiLower(c);
  });
  return ext;
}

std::string typeNameOf(const std::type_info &type) {
  const PhTypeInfo *info = PhTypeRegistry::findType(&type);
  return info ? info->name() : std::string{};
}

PhPropertyInfo *propertyInChain(PhTypeInfo *type, std::string_view name) {
  return type ? type->resolveProperty(name, nullptr, nullptr) : nullptr;
}

struct Planner {
  PhPluginServer &plugins;
  fs::path root;
  fs::path assets;
  PhExportReport report;

  // plugin -> why; ordered so the report reads the same each time.
  std::map<std::string, std::set<std::string>> needs;
  std::map<std::string, std::string> unknownTypes;
  // plugin -> a compiled language of its the project's scripts are in.
  std::map<std::string, std::string> compiledLanguages;
  bool hasMovies = false;
  bool hasOutputs = false;
  // A scene to look at, and a canvas or a camera to see one by.
  bool hasPictures = false;
  bool hasViews = false;
  std::vector<fs::path> shaderGraphs; // their .asset files
  std::string protectedLicense;       // of the first protected asset
  // What is not for commercial use, as a person knows it. All the files of a
  // model are the same work.
  std::set<std::string> nonCommercial;
  // The code of its Point Code nodes, and where it is.
  std::map<std::string, std::string> pointCodes;

  std::string relative(const fs::path &path) const {
    return PhFilePath::toUtf8(path.lexically_relative(root));
  }

  void need(const std::string &plugin, std::string reason) {
    if (!plugin.empty())
      needs[plugin].insert(std::move(reason));
  }

  void type(const std::string &name, const std::string &where) {
    if (name.empty())
      return;
    if (const std::string owner = plugins.pluginForType(name); !owner.empty()) {
      need(owner, std::format("{}: {}", where, name));
      return;
    }
    PhTypeInfo *info = PhTypeRegistry::findType(name);
    if (!info) {
      unknownTypes.emplace(name, where);
      return;
    }
    if (PhTypeRegistry::isDerivedFrom(name, "MovieResource"))
      hasMovies = true;
    const std::string kinds = info->inheritedMeta(PhMeta::UsesProviders);
    std::istringstream words(kinds);
    for (std::string kind; words >> kind;)
      for (const auto &owner : PhProvided::ownersOf(kind))
        need(owner, std::format("{}: {} works through a {} provider", where,
                                name, kind));
  }

  void provider(const std::string &kind, std::string name,
                const std::string &where) {
    const bool named = !name.empty();
    if (!named)
      name = PhProvided::defaultOf(kind);
    if (name.empty())
      return;
    if (!PhProvided::isKnown(kind, name)) {
      report.warnings.push_back(
          std::format("{} names {} '{}', which nothing installed here "
                      "provides",
                      where, kind, name));
      return;
    }
    need(PhProvided::ownerOf(kind, name),
         std::format("{}: {} '{}'{}", where, kind, name,
                     named ? "" : " (the default)"));
  }

  void nameFromProvider(const std::string &kind, const std::string &name,
                        const std::string &where) {
    const std::string by = PhProvided::defaultOf(kind);
    if (by.empty())
      report.warnings.push_back(std::format(
          "{} names '{}', which takes a {} provider, and there is none here",
          where, name, kind));
    else
      need(PhProvided::ownerOf(kind, by),
           std::format("{}: {} '{}' knows '{}'", where, kind, by, name));
  }

  // Types and provider names anywhere in one file's tree.
  void archive(const PhArchive &node, PhTypeInfo *owner,
               const std::string &where) {
    if (node.isArray()) {
      for (const auto &element : node.elements())
        archive(element, owner, where);
      return;
    }
    if (!node.isObject())
      return;

    if (const PhArchive *declared = node.find("__type");
        declared && declared->isString()) {
      type(declared->asString(), where);
      if (const PhArchive *code = node.find("code");
          code && code->isString() && declared->asString() == "PointCodeNode")
        pointCodes.emplace(code->asString(), where);
      // One is added turned off, and without its target it goes nowhere.
      if (declared->asString() == "OutputLayerComponent") {
        const PhArchive *on = node.find("outputEnabled");
        const PhArchive *target = node.find("target");
        if (on && on->isBool() && on->asBool() && target &&
            target->isString() && !target->asString().empty())
          hasOutputs = true;
      }
      const std::string name = declared->asString();
      hasPictures = hasPictures || name == "Scene3d" || name == "Scene2d" ||
                    name == "SceneComposite";
      hasViews = hasViews || name == "CanvasLayerComponent" ||
                 name == "CameraComponent3d" || name == "CameraComponent2d";
      owner = PhTypeRegistry::findType(name);
    }

    for (const auto &[key, value] : node.members()) {
      if (owner && value.isString())
        if (PhPropertyInfo *property = propertyInChain(owner, key)) {
          if (const std::string kind = property->meta(PhMeta::ProviderKind);
              !kind.empty())
            provider(kind, value.asString(), where);
          if (const std::string kind =
                  property->meta(PhMeta::NamesFromProvider);
              !kind.empty() && !value.asString().empty())
            nameFromProvider(kind, value.asString(), where);
        }
      // Below here the keys are a value's own, not this type's.
      archive(value, nullptr, where);
    }
  }

  // Who reads an asset's source file: the codec the engine would pick for it,
  // or the ML backend for a model.
  void source(const fs::path &file, const std::string &assetType,
              const std::string &where) {
    const std::string ext = extensionOf(file);
    std::vector<uint8_t> header(64);
    size_t headerSize = 0;
    if (std::ifstream in(file, std::ios::binary); in) {
      in.read(reinterpret_cast<char *>(header.data()),
              static_cast<std::streamsize>(header.size()));
      headerSize = static_cast<size_t>(in.gcount());
    }

    const auto codec = [&](const auto *found) {
      if (found)
        need(plugins.pluginForType(typeNameOf(typeid(*found))),
             std::format("{}: .{} is read by {}", where, ext,
                         typeNameOf(typeid(*found))));
    };
    codec(Ph3dCodecForExtension(ext));
    codec(PhImageCodecs().findIf([&](const PhImageCodecInterface &c) {
      return c.canDecode(header.data(), headerSize, ext.c_str());
    }));
    codec(PhPointCloudCodecs().findIf([&](const PhPointCloudCodecInterface &c) {
      return c.canDecode(ext.c_str());
    }));
    codec(PhVolumeCodecFor(PhFilePath::toUtf8(file)));
    codec(PhAudioCodecFor(header.data(), headerSize, ext));

    // Several codecs may claim a table's extension; the one that has to come
    // along is the one that manages to read it.
    if (PhTypeRegistry::isDerivedFrom(assetType, "ColorLutResource")) {
      PhFile table(PhFilePath::toUtf8(file));
      if (table.open(PhFile::ReadOnly)) {
        const auto bytes = table.readAllBytes();
        PhColorLut lut;
        codec(PhDecodeColorLut(bytes.data(), bytes.size(), lut, ext));
      }
    }

    if (PhTypeRegistry::isDerivedFrom(assetType, "ModelResource"))
      if (const auto backend = phMlBackendForPath(PhFilePath::toUtf8(file)))
        provider("ml", backend->name(), where);
  }

  void asset(const fs::path &path, const PhArchive &doc) {
    const std::string where = relative(path);
    const std::string assetType =
        doc.find("type") ? doc.find("type")->asString() : std::string{};
    type(assetType, where);
    if (PhTypeRegistry::isDerivedFrom(assetType, "CompiledGraphResource"))
      shaderGraphs.push_back(path);
    if (const PhArchive *origin = doc.find("origin")) {
      const std::string license = origin->value("license", "");
      if (origin->value("isProtected", false)) {
        if (report.protectedAssets.empty())
          protectedLicense = license;
        report.protectedAssets.push_back(where);
      }
      if (origin->value("isNonCommercial", false)) {
        report.nonCommercialAssets.push_back(where);
        nonCommercial.insert(std::format(
            "{} ({})", origin->value("name", where.c_str()), license));
      }
    }
    // What was changed on it since its file was read.
    if (const PhArchive *changed = doc.find("overrides"))
      archive(*changed, PhTypeRegistry::findType(assetType), where);
    const PhArchive *src = doc.find("source");
    if (!src || src->asString().empty())
      return;
    const fs::path file =
        PhFilePath::fromUtf8(PhFile::resolvePath(src->asString()));
    if (PhFile::exists(PhFilePath::toUtf8(file)))
      source(file, assetType, where);
  }

  void script(const fs::path &path) {
    auto *scripting = PhEngine::instance().findSubsystem<PhScriptingServer>();
    if (!scripting)
      return;
    const std::string language =
        scripting->getLanguageForExtension(extensionOf(path));
    if (language.empty())
      return;
    const std::string where = relative(path);
    provider("scripting", language, where);
    if (scripting->languageCaps(language).compile &&
        PhProvided::isKnown("scripting", language))
      compiledLanguages[PhProvided::ownerOf("scripting", language)] = language;
  }

  void scan() {
    std::error_code error;
    std::set<std::string> scriptsSeen;
    for (auto it = fs::recursive_directory_iterator(
             assets, fs::directory_options::skip_permission_denied, error);
         it != fs::recursive_directory_iterator(); it.increment(error)) {
      if (error)
        break;
      const fs::path &path = it->path();
      if (it->is_directory() && path.filename() == ".phantom") {
        it.disable_recursion_pending();
        continue;
      }
      if (!it->is_regular_file())
        continue;
      if (isArchiveFile(path)) {
        auto doc = readArchive(path);
        if (!doc) {
          report.warnings.push_back(
              std::format("{} could not be read", relative(path)));
          continue;
        }
        if (path.extension() == ".asset")
          asset(path, *doc);
        else
          archive(*doc, nullptr, relative(path));
      } else {
        script(path);
      }
    }
  }

  // The shaders of the project's graphs and points, compiled here: the machine
  // that runs the export has no compiler. One made on another machine, or never
  // opened on this one, has none yet.
  void shaders() {
    auto &assets = PhEngine::instance().getSubsystem<PhAssetServer>();
    std::vector<
        std::pair<std::string, std::shared_ptr<PhCompiledGraphResource>>>
        graphs;
    // All asked for first, so that they compile side by side.
    for (const fs::path &path : shaderGraphs) {
      auto graph = std::dynamic_pointer_cast<PhCompiledGraphResource>(
          assets.openAsset(PhFilePath::toUtf8(path)));
      if (!graph) {
        report.errors.push_back(
            std::format("{} could not be opened", relative(path)));
        continue;
      }
      graph->load();
      graphs.emplace_back(relative(path), std::move(graph));
    }
    std::vector<std::pair<std::string, std::shared_ptr<PhPointCode>>> codes;
    for (const auto &[text, where] : pointCodes) {
      codes.emplace_back(where, PhPointCode::of(text));
      codes.back().second->build();
    }
    const auto tell = [&](const std::string &where,
                          const PhDiagnostic &status) {
      if (status.severity == PhSeverity::Error)
        report.errors.push_back(std::format("{}: {}", where, status.message));
      else if (status.severity == PhSeverity::Warning)
        report.warnings.push_back(std::format("{}: {}", where, status.message));
    };
    for (const auto &[where, code] : codes)
      if (code->waitBuilt(kShaderTimeout))
        tell(where, code->status());
      else
        report.errors.push_back(std::format("{} is still compiling", where));
    for (const auto &[where, graph] : graphs) {
      if (!graph->waitBuilt(kShaderTimeout)) {
        report.errors.push_back(std::format("{} is still compiling", where));
        continue;
      }
      tell(where, graph->status());
    }
  }

  // The files a plugin made in the project that go where it runs.
  std::vector<std::string> filesOf(const std::string &id) const {
    std::vector<std::string> files;
    if (const PhPluginManifest *manifest = plugins.manifestOf(id))
      for (std::string file : manifest->exportFiles) {
        if (const auto at = file.find("{platform}"); at != std::string::npos)
          file.replace(at, 10, PhPluginManifest::platformTag());
        std::error_code error;
        if (fs::exists(root / PhFilePath::fromUtf8(file), error))
          files.push_back(std::move(file));
      }
    return files;
  }

  // What the settings, the manifests and the machine add to what was found.
  void settle() {
    const auto *settings = PhSettingsServer::section<PhExportSettings>();
    const auto *project = PhSettingsServer::section<PhPluginSettings>();

    if (settings)
      for (const auto &id : settings->include)
        need(id, "Export settings: include");
    // What the project says it uses runs where it is exported, as here, even
    // where nothing in its files names it (a script that imports it).
    if (project && !project->isLegacy())
      for (const auto &id : project->enabled)
        need(id, "the project uses it (Plugins)");

    // Dependencies to a fixed point.
    for (bool grew = true; grew;) {
      grew = false;
      for (const auto &[id, reasons] : std::map(needs)) {
        const PhPluginManifest *manifest = plugins.manifestOf(id);
        if (!manifest)
          continue;
        for (const auto &dependency : manifest->depends)
          if (!dependency.optional && !needs.contains(dependency.id)) {
            need(dependency.id, std::format("needed by {}", id));
            grew = true;
          }
      }
    }

    for (const auto &[id, reasons] : needs) {
      const std::string why = *reasons.begin();
      const PhPluginManifest *manifest = plugins.manifestOf(id);
      if (manifest && !manifest->exportShips &&
          !reasons.contains("Export settings: include")) {
        // Its work is done: what it made goes, whatever the project says of
        // the plugin itself.
        std::ranges::move(filesOf(id), std::back_inserter(report.files));
        continue;
      }
      if (settings &&
          std::ranges::find(settings->exclude, id) != settings->exclude.end()) {
        if (!reasons.contains("Export settings: include"))
          report.warnings.push_back(std::format(
              "{} is left out (Export settings) although {}", id, why));
        continue;
      }
      if (project && !plugins.isUsedByProject(id)) {
        report.warnings.push_back(std::format(
            "{} is needed ({}) but this project does not use it (Plugins), "
            "so the runtime would not load it",
            id, why));
        continue;
      }
      const PhPluginInfo *info = plugins.pluginInfo(id);
      if (!info || info->bundleDir.empty()) {
        report.errors.push_back(std::format(
            "{} is needed ({}) but is not installed here", id, why));
        continue;
      }
      if (info->state != PhPluginState::Active)
        report.warnings.push_back(std::format(
            "{} is shipped but did not run here: {}", id, info->statusMessage));

      PhExportPlugin shipped{.id = id, .bundle = info->bundleDir};
      for (const auto &reason : reasons) {
        if (shipped.reasons.size() == kReasonsShown) {
          shipped.reasons.push_back(
              std::format("and {} more", reasons.size() - kReasonsShown));
          break;
        }
        shipped.reasons.push_back(reason);
      }
      shipped.files = filesOf(id);
      // A compiled language ships its build ([export] project_files, under
      // .phantom/); without one, the machine that runs it has to build.
      if (const auto compiled = compiledLanguages.find(id);
          compiled != compiledLanguages.end() &&
          std::ranges::none_of(shipped.files, [](const std::string &file) {
            return file.starts_with(".phantom/");
          }))
        report.warnings.push_back(std::format(
            "The {} scripts have not been built here, so the machine that "
            "runs the export needs the {} toolchain: open the project in "
            "the editor once before exporting",
            compiled->second, compiled->second));
      report.plugins.push_back(std::move(shipped));
    }

    for (const auto &info : plugins.plugins())
      if (std::ranges::find(report.plugins, info.id, &PhExportPlugin::id) ==
          report.plugins.end())
        report.leftOut.push_back(info.id);

    // A movie's video codec is chosen by what is inside the file, which a
    // scan by name cannot see.
    if (hasMovies) {
      PhTypeInfo *base = PhTypeRegistry::findType("VideoCodecInterface");
      for (PhTypeInfo *codec : PhTypeRegistry::getAllDerivedTypes(base))
        if (const std::string owner = plugins.pluginForType(codec->name());
            !owner.empty() &&
            std::ranges::find(report.leftOut, owner) != report.leftOut.end())
          report.warnings.push_back(std::format(
              "Movies encoded for {} need it: name it in Export settings' "
              "include if any are",
              owner));
    }

    for (const auto &[name, where] : unknownTypes)
      report.warnings.push_back(std::format(
          "{} names {}, which no plugin installed here provides", where, name));
  }

  // As PhSceneServer::openSceneAsset would say.
  static bool opens(const std::string &scene) {
    const PhAsset *asset =
        PhEngine::instance().getSubsystem<PhAssetServer>().findByPath(scene);
    if (!asset)
      return false;
    PhTypeInfo *info = PhTypeRegistry::findType(asset->typeName);
    return PhTypeRegistry::isDerivedFrom(asset->typeName, "Scene") ||
           (info && !info->inheritedMeta(PhMeta::EditedIn).empty());
  }

  // What the export is made as, and what the application is.
  void application(const PhProject &project) {
    const auto *settings = PhSettingsServer::section<PhExportSettings>();
    const PhExportSettings chosen = settings ? *settings : PhExportSettings{};
    report.form = chosen.form;
    std::string program = kRuntimeProgram;
    if (const auto *launch = PhSettingsServer::section<PhLaunchSettings>();
        !launch || launch->scenes.empty())
      report.warnings.push_back(
          "No scene opens at launch, so there is nothing for it to run: name "
          "them in Settings > Project > Scenes at Launch");
    else
      for (const std::string &scene : launch->scenes)
        if (!opens(scene))
          report.warnings.push_back(std::format(
              "{} is to open at launch, and is no scene of the project",
              scene));
    if (chosen.form == PhExportForm::Application) {
      report.app = {.name = chosen.name.empty() ? project.name() : chosen.name,
                    .company = chosen.company,
                    .version = chosen.version,
                    .remoteManagement = chosen.remoteManagement,
                    .siteSetup = chosen.siteSetup};
      program = report.app.name;
      std::string problem = PhExportedApp::problemWithName(report.app.name);
      if (problem.empty() && !report.app.company.empty())
        problem = PhExportedApp::problemWithName(report.app.company);
      if (!problem.empty())
        report.errors.push_back("The application: " + problem);
      // Without an output it has a window of its own (PhShowWindow).
      if (!hasOutputs && !hasPictures)
        report.warnings.push_back(
            "The project has no 3D, 2D or composite scene, so the application "
            "shows no window");
      else if (!hasOutputs && !hasViews)
        report.warnings.push_back(
            "No scene has a camera or a canvas, so the application shows an "
            "empty window: add a camera");
      icon(chosen.icon);
      report.packs = chosen.packs;
      if (chosen.packs) {
        report.encryption = chosen.encryption;
        report.compressTextures = chosen.compressTextures;
      }
      if (chosen.carriesOutputs)
        outputs();
      package(chosen);
    } else if (!hasOutputs) {
      report.warnings.push_back(
          "No canvas has an output that is on and has a target, so the runtime "
          "shows no window: give one an output, or export an application, "
          "which has a window of its own");
    }
    protect(chosen);
    tellOfNonCommercial();
#if defined(_WIN32)
    program += ".exe";
#elif defined(__APPLE__)
    if (chosen.form == PhExportForm::Application)
      program += ".app";
#endif
    report.program = program;
  }

  // What is under a licence that asks that nobody can take it out.
  void protect(const PhExportSettings &chosen) {
    if (report.protectedAssets.empty())
      return;
    std::string what = report.protectedAssets.front();
    if (const size_t more = report.protectedAssets.size() - 1; more > 0)
      what += std::format(" and {} more", more);
    what += std::format(" ({}): nobody may be able to take it out",
                        protectedLicense);
    if (chosen.form == PhExportForm::Folder) {
      report.warnings.push_back(
          what + ". This folder has it as a file, so keep the folder to "
                 "yourself, and hand on an application instead");
      return;
    }
    if (!chosen.packs || chosen.encryption == PhExportEncryption::None)
      report.errors.push_back(
          what + ". Pack the project into one file, and encrypt it");
    if (chosen.remoteManagement)
      report.errors.push_back(what + ". Turn off remote management (MCP)");
  }

  // Whether a use is a commercial one is for people to say.
  void tellOfNonCommercial() {
    constexpr size_t kNamed = 3;
    if (nonCommercial.empty())
      return;
    std::string what;
    size_t named = 0;
    for (const std::string &work : nonCommercial)
      if (named < kNamed)
        what += (named++ == 0 ? "" : ", ") + work;
    if (const size_t more = nonCommercial.size() - named; more > 0)
      what += std::format(" and {} more", more);
    report.warnings.push_back(
        "Not for commercial use: " + what +
        ". Do not sell this or use it in paid work, unless who made them "
        "allows it");
  }

  // One file to hand on and a signature, and what this machine lacks for them.
  void package(const PhExportSettings &chosen) {
    const auto *own = PhSettingsServer::section<PhSigningSettings>();
    [[maybe_unused]] const PhSigningSettings signing =
        own ? *own : PhSigningSettings{};
#if defined(_WIN32)
    if (chosen.isSigned) {
      std::string error;
      report.signer = PhProgramSigner::of(signing, error);
      if (!report.signer)
        report.errors.push_back(error);
    }
    if (chosen.installer) {
      report.installerMaker = phFindInstallerMaker();
      if (report.installerMaker.empty())
        report.errors.push_back(
            "An installer needs NSIS, which this computer does not have: get "
            "it from https://nsis.sourceforge.io");
    }
#elif defined(__APPLE__)
    if (chosen.isSigned) {
      if (signing.certificate.empty())
        report.errors.push_back(
            "Signing needs a certificate: give the name of one in the "
            "keychain (Developer ID Application: ...) in Settings > Export > "
            "Signing");
      report.macSigning = {signing.certificate, signing.notary};
      if (signing.notary.empty())
        report.warnings.push_back(
            "It is signed but not notarized, so a Mac that downloads it asks "
            "its owner to allow it: name the profile of notarytool in "
            "Settings > Export > Signing");
    }
    if (chosen.installer)
      report.installerMaker = "hdiutil";
#else
    if (chosen.isSigned)
      report.warnings.push_back(
          "It is not signed: programs for Linux have no signature");
    if (chosen.installer)
      report.installerMaker = PhProcess::findProgram("tar");
#endif
  }

  void icon(const std::string &file) {
    if (file.empty())
      return;
    std::string error;
#ifdef _WIN32
    report.icon = phReadProgramIcon(file, error);
#else
    report.icon = phReadProgramIcon(file, error, 1024);
    // An .ico may hold others, which only Windows reads.
    std::erase_if(report.icon, [](const PhProgramIcon &picture) {
      constexpr uint8_t kPng[] = {0x89, 'P', 'N', 'G'};
      return picture.bytes.size() < std::size(kPng) ||
             !std::equal(std::begin(kPng), std::end(kPng),
                         picture.bytes.begin());
    });
    if (report.icon.empty() && error.empty())
      error = std::format("The icon {} holds no PNG: give a picture", file);
#endif
    if (report.icon.empty())
      report.errors.push_back(error);
  }

  void outputs() {
    const auto &server = PhEngine::instance().getSubsystem<PhSettingsServer>();
    PhArchive root = PhArchive::object();
    for (const char *section : {"OutputBindings", "AudioSettings"}) {
      PhArchive changed = server.changesOf(section);
      // Off while it was made: an application that begins so shows nothing.
      changed.remove("outputEnabled");
      if (!changed.members().empty())
        root[section] = std::move(changed);
    }
    if (!root.members().empty())
      report.userDefaults = root.dump(PhArchive::Format::TOML);
  }
};

PhExportReport plan() {
  auto &engine = PhEngine::instance();
  // A project is open only in a started engine, so its servers are all there.
  const PhProject *project = engine.project();
  if (!project) {
    PhExportReport empty;
    empty.errors.push_back("No project is open");
    return empty;
  }

  Planner planner{.plugins = engine.getSubsystem<PhPluginServer>(),
                  .root = PhFilePath::fromUtf8(project->root()),
                  .assets = PhFilePath::assetsRoot()};
  planner.scan();
  // Before what the plugins made is listed: this is some of it.
  planner.shaders();
  planner.settle();
  planner.application(*project);

  if (!engine.getSubsystem<PhSceneServer>().modifiedScenes().empty())
    planner.report.warnings.push_back(
        "Some scenes have unsaved changes, which are not exported");
  if (!engine.getSubsystem<PhAssetServer>().modifiedAssets().empty())
    planner.report.warnings.push_back(
        "Some assets have unsaved changes, which are not exported");

  planner.report.project = PhFilePath::toUtf8(planner.root);
  planner.report.succeeded = planner.report.errors.empty();
  return std::move(planner.report);
}

int64_t copyTree(const fs::path &from, const fs::path &to,
                 std::error_code &error, const fs::path &skip = {}) {
  int64_t bytes = 0;
  if (fs::is_regular_file(from, error)) {
    fs::create_directories(to.parent_path(), error);
    fs::copy_file(from, to, fs::copy_options::overwrite_existing, error);
    if (!error) {
      // The run permission is the one that matters, and not every
      // implementation carries it across.
      fs::permissions(to, fs::status(from).permissions(), error);
      bytes += static_cast<int64_t>(fs::file_size(to, error));
    }
    return bytes;
  }
  fs::create_directories(to, error);
  for (auto it = fs::recursive_directory_iterator(from, error);
       !error && it != fs::recursive_directory_iterator();
       it.increment(error)) {
    if (!skip.empty() && it->is_directory() && it->path().filename() == skip) {
      it.disable_recursion_pending();
      continue;
    }
    const fs::path target = to / it->path().lexically_relative(from);
    if (it->is_directory()) {
      fs::create_directories(target, error);
    } else if (it->is_symlink()) {
      // Versioned libraries are a file and links to it; the links stay links.
      fs::copy_symlink(it->path(), target, error);
    } else if (it->is_regular_file()) {
      bytes += copyTree(it->path(), target, error);
    }
    if (error)
      break;
  }
  return bytes;
}

// Where the parts of an export go in its folder. An application of macOS is a
// bundle, which has a place for each kind of them (PhMacApplication); anything
// else is one folder.
struct Places {
  fs::path program;   // the file itself
  fs::path libraries; // a folder, as is
  fs::path files;     // what is exe:// to the program
};
Places placesIn(const fs::path &folder, const PhExportReport &report) {
  const fs::path program = PhFilePath::fromUtf8(report.program);
#ifdef __APPLE__
  if (report.form == PhExportForm::Application) {
    const fs::path contents = folder / program / "Contents";
    return {contents / "MacOS" / PhFilePath::fromUtf8(report.app.name),
            contents / "Frameworks", contents / "Resources"};
  }
#endif
  return {folder / program, folder, folder};
}

// The folder is fine to write into: absent, empty, or an earlier export.
bool prepareFolder(const fs::path &folder, const fs::path &project,
                   PhExportReport &report) {
  std::error_code error;
  const fs::path out = fs::weakly_canonical(folder, error);
  const fs::path in = fs::weakly_canonical(project, error);
  const auto inside = [](const fs::path &child, const fs::path &parent) {
    const auto rel = child.lexically_relative(parent);
    return !rel.empty() && *rel.begin() != "..";
  };
  if (out == in || inside(out, in) || inside(in, out)) {
    report.errors.push_back("The export folder and the project overlap");
    return false;
  }
  if (!fs::exists(out, error))
    return true;
  if (!fs::is_directory(out, error)) {
    report.errors.push_back(
        std::format("{} is a file, not a folder", PhFilePath::toUtf8(out)));
    return false;
  }
  if (fs::is_empty(out, error))
    return true;
  if (!fs::exists(out / kReportFile, error) && !PhExportedApp::isIn(out)) {
    report.errors.push_back(
        std::format("{} is not empty and is not an earlier export",
                    PhFilePath::toUtf8(out)));
    return false;
  }
  for (const auto &entry : fs::directory_iterator(out, error))
    fs::remove_all(entry.path(), error);
  if (error) {
    report.errors.push_back(std::format(
        "Could not clear {}: {}", PhFilePath::toUtf8(out), error.message()));
    return false;
  }
  return true;
}

void copyRuntime(const fs::path &folder, PhExportReport &report) {
  // exe:// does not move while a program runs, so any thread may ask.
  const fs::path list = PhFilePath::resolve(kRuntimeFiles);
  std::ifstream in(list);
  if (!in) {
    report.errors.push_back(std::format(
        "{} is missing: this program does not know which files are the "
        "runtime's",
        PhFilePath::toUtf8(list)));
    return;
  }
  const fs::path exe = PhFilePath::exeRoot();
  const Places places = placesIn(folder, report);
  std::error_code error;
  // Beside this program, or where its bundle has it.
  const auto whereIs = [&](const fs::path &name) {
#ifdef __APPLE__
    for (const char *part : {"MacOS", "Frameworks"})
      if (const fs::path file = exe.parent_path() / part / name;
          exe.filename() == "Resources" && fs::exists(file, error))
        return file;
#endif
    return exe / name;
  };
  for (std::string line; std::getline(in, line);) {
    if (line.empty())
      continue;
    const bool isProgram = PhFilePath::fromUtf8(line).stem() ==
                           PhFilePath::fromUtf8(kRuntimeProgram);
    const fs::path name = PhFilePath::fromUtf8(line);
    const fs::path from = whereIs(name);
    if (!fs::exists(from, error)) {
      report.warnings.push_back(
          std::format("{} is not beside this program", line));
      continue;
    }
    // An application called as something else that lies beside it.
    if (!isProgram && places.files / name == places.program) {
      report.errors.push_back(std::format(
          "The application cannot be called {}, as one of its files is",
          report.app.name));
      return;
    }
    const fs::path target = isProgram ? places.program
                            : name.extension() == ".dylib"
                                ? places.libraries / name
                                : places.files / name;
    report.bytes += copyTree(from, target, error);
    if (error) {
      report.errors.push_back(
          std::format("Could not copy {}: {}", line, error.message()));
      return;
    }
  }
}

bool writeFile(const fs::path &file, const auto &bytes) {
  std::ofstream out(file, std::ios::binary);
  out.write(reinterpret_cast<const char *>(bytes.data()),
            static_cast<std::streamsize>(bytes.size()));
  out.close();
  return static_cast<bool>(out);
}

#ifdef __APPLE__
// Beside its program, what the system asks a bundle for.
void makeBundle(const Places &places, PhExportReport &report) {
  const fs::path contents = places.files.parent_path();
  std::string icon = "Icon";
  std::error_code error;
  if (const std::vector<uint8_t> icns = phMacIcon(report.icon); !icns.empty()) {
    if (!writeFile(places.files / (icon + ".icns"), icns))
      report.errors.push_back("Could not write its icon");
  } else {
    // This program's, as the runtime has on Windows; a build tree has none.
    icon = "PhantomStudio";
    const fs::path ours = PhFilePath::exeRoot() / (icon + ".icns");
    if (fs::exists(ours, error))
      report.bytes += copyTree(ours, places.files / ours.filename(), error);
    else
      icon.clear();
  }
  // It runs where this program does.
  std::ifstream in(PhFilePath::exeRoot().parent_path() / "Info.plist",
                   std::ios::binary);
  const std::string info((std::istreambuf_iterator<char>(in)), {});
  if (!writeFile(contents / "Info.plist",
                 phMacInfo(report.app, icon, phMinimumSystemOf(info))))
    report.errors.push_back("Could not write its Info.plist");
}
#endif

// What makes the runtime copied an application of its own.
void makeApplication(const fs::path &folder, PhExportReport &report) {
  if (report.form != PhExportForm::Application)
    return;
  const Places places = placesIn(folder, report);
  if (!report.app.write(places.files))
    report.errors.push_back(
        std::format("Could not write {}", PhExportedApp::kFile));
  if (!report.userDefaults.empty() &&
      !writeFile(places.files / PhExportedApp::kUserDefaults,
                 report.userDefaults))
    report.errors.push_back(
        std::format("Could not write {}", PhExportedApp::kUserDefaults));
#ifdef __APPLE__
  makeBundle(places, report);
#endif
  const std::string problem = phDressProgram(PhFilePath::toUtf8(places.program),
                                             {.name = report.app.name,
                                              .company = report.app.company,
                                              .version = report.app.version,
                                              .icon = report.icon});
  if (!problem.empty())
    report.errors.push_back(std::format(
        "Could not make {} the application's: {}", report.program, problem));
}

void copyPlugins(const fs::path &folder, PhExportReport &report) {
  const fs::path plugins = placesIn(folder, report).files / "plugins";
  std::error_code error;
  for (const auto &plugin : report.plugins) {
    const fs::path bundle = PhFilePath::fromUtf8(plugin.bundle);
    report.bytes += copyTree(bundle, plugins / bundle.filename(), error);
    if (error) {
      report.errors.push_back(std::format("Could not copy plugin {}: {}",
                                          plugin.id, error.message()));
      return;
    }
  }
}

void copyPluginFiles(const fs::path &folder, PhExportReport &report) {
  const fs::path root = PhFilePath::fromUtf8(report.project);
  const fs::path project =
      placesIn(folder, report).files / PhExportedApp::kProject;
  std::vector<std::string> files = report.files;
  for (const auto &plugin : report.plugins)
    files.insert(files.end(), plugin.files.begin(), plugin.files.end());
  std::error_code error;
  for (const auto &file : files) {
    const fs::path relative = PhFilePath::fromUtf8(file);
    report.bytes += copyTree(root / relative, project / relative, error);
    if (error) {
      report.errors.push_back(
          std::format("Could not copy {}: {}", file, error.message()));
      return;
    }
  }
}

// A file name beside `dir` that nothing else uses yet.
fs::path freeName(const fs::path &dir, const fs::path &name) {
  fs::path candidate = dir / name;
  for (int n = 1; fs::exists(candidate); ++n)
    candidate = dir / PhFilePath::fromUtf8(std::format(
                          "{} ({}){}", PhFilePath::toUtf8(name.stem()), n,
                          PhFilePath::toUtf8(name.extension())));
  return candidate;
}

// Brings files the project only points at into the copy, and makes their
// assets say so: on the machine that runs the show they are not where they
// were.
void bringReferencesIn(const fs::path &assets, const fs::path &projectRoot,
                       PhExportReport &report) {
  std::error_code error;
  std::vector<fs::path> assetFiles;
  for (auto it = fs::recursive_directory_iterator(assets, error);
       !error && it != fs::recursive_directory_iterator(); it.increment(error))
    if (it->is_regular_file() && it->path().extension() == ".asset")
      assetFiles.push_back(it->path());

  for (const auto &path : assetFiles) {
    const std::string file = PhFilePath::toUtf8(path);
    auto doc = PhArchiveFile::read(file, PhArchive::Format::TOML);
    if (!doc)
      continue;
    const PhArchive *mode = doc->find("mode");
    const PhArchive *src = doc->find("source");
    if (!mode || mode->asString() != "Reference" || !src)
      continue;

    // Copied out: writing the asset below replaces the node it is read from.
    const std::string original = src->asString();
    // A file in the project's repository is named from the project
    // ("project://../data/clip.mp4"): from the project exported, whichever
    // project the engine has open.
    const fs::path source =
        original.starts_with(PhFilePath::ProjectPrefix)
            ? projectRoot / PhFilePath::fromUtf8(original.substr(
                                PhFilePath::ProjectPrefix.size()))
            : PhFilePath::fromUtf8(original);
    if (!fs::is_regular_file(source, error)) {
      report.warnings.push_back(
          std::format("{} points at {}, which is not on this machine",
                      PhFilePath::toUtf8(path.filename()), original));
      continue;
    }
    const fs::path target = freeName(path.parent_path(), source.filename());
    report.bytes += copyTree(source, target, error);
    if (error) {
      report.errors.push_back(
          std::format("Could not copy {}: {}", original, error.message()));
      return;
    }
    (*doc)["mode"] = PhArchive(std::string("Copy"));
    (*doc)["source"] = PhArchive(
        "assets://" + PhFilePath::toUtf8(target.lexically_relative(assets)));
    PhArchiveFile::write(file, std::move(*doc), PhArchive::Format::TOML);
    report.copied.push_back(original);
    const std::string ext = extensionOf(source);
    if (ext == "gltf" || ext == "obj" || ext == "usd" || ext == "usda" ||
        ext == "usdc")
      report.warnings.push_back(std::format(
          "{} may name files beside it, which are not copied: import it "
          "with Copy instead",
          original));
  }
}

void copyProject(const fs::path &folder, PhExportReport &report) {
  const fs::path root = PhFilePath::fromUtf8(report.project);
  fs::path assets = root / "assets";
  // Where the project keeps its assets, as its file says.
  if (auto doc = PhArchiveFile::read(PhFilePath::toUtf8(root / "phantom.toml"),
                                     PhArchive::Format::TOML))
    if (const PhArchive *paths = doc->find("paths"))
      if (const PhArchive *dir = paths->find("assets"); dir && dir->isString())
        assets = root / PhFilePath::fromUtf8(dir->asString());
  const fs::path out = placesIn(folder, report).files / PhExportedApp::kProject;
  std::error_code error;

  for (const char *name : {"phantom.toml", "settings.toml"})
    if (fs::exists(root / name, error))
      report.bytes += copyTree(root / name, out / name, error);

  fs::path rel = assets.lexically_relative(root);
  if (rel.empty() || *rel.begin() == "..") {
    // Assets kept outside the project come in as its assets folder.
    rel = "assets";
    if (auto doc = PhArchiveFile::read(PhFilePath::toUtf8(out / "phantom.toml"),
                                       PhArchive::Format::TOML)) {
      (*doc)["paths"]["assets"] = PhArchive(std::string("assets"));
      PhArchiveFile::write(PhFilePath::toUtf8(out / "phantom.toml"),
                           std::move(*doc), PhArchive::Format::TOML);
    }
  }
  report.bytes += copyTree(assets, out / rel, error, ".phantom");
  if (error) {
    report.errors.push_back(
        std::format("Could not copy the project: {}", error.message()));
    return;
  }
  bringReferencesIn(out / rel, root, report);
}

// The key of a file of its own beside the export: the one that is there, or a
// new one.
std::optional<PhPackKey> keyBeside(const fs::path &folder,
                                   PhExportReport &report) {
  const fs::path file =
      folder.parent_path() /
      PhFilePath::fromUtf8(report.app.name + PhExportedApp::kKeyExtension);
  std::string problem;
  auto key = PhExportedApp::readKey(file, problem);
  if (std::error_code none; !key && problem.empty() && !fs::exists(file, none))
    if ((key = PhPackKey::make())) {
      std::ofstream out(file, std::ios::binary);
      // Before it holds anything. Windows keeps a folder's own rules.
      fs::permissions(file, fs::perms::owner_read | fs::perms::owner_write,
                      none);
      out << key->toText() << '\n';
      out.close();
      if (!out)
        key.reset();
    }
  if (!key)
    report.errors.push_back(
        problem.empty() ? std::format("Could not write the key {}",
                                      PhFilePath::toUtf8(file))
                        : problem + ": move it away for a new one to be made");
  report.keyFile = PhFilePath::toUtf8(file);
  return key;
}

void packProject(const fs::path &folder, PhExportReport &report) {
  if (!report.packs)
    return;
  const Places places = placesIn(folder, report);
  const fs::path project = places.files / PhExportedApp::kProject;
  std::string assets = "assets";
  if (const auto doc =
          PhArchiveFile::read(PhFilePath::toUtf8(project / "phantom.toml"),
                              PhArchive::Format::TOML))
    if (const PhArchive *paths = doc->find("paths"))
      assets = paths->value("assets", assets);
  std::optional<PhPackKey> key;
  if (report.encryption == PhExportEncryption::KeyInFile) {
    key = keyBeside(folder, report);
    if (!key)
      return;
  } else if (report.encryption == PhExportEncryption::KeyInProgram) {
    key = PhPackKey::make();
    const std::string problem =
        key ? phPutKeyInProgram(PhFilePath::toUtf8(places.program), *key)
            : "there are no random numbers";
    if (!problem.empty()) {
      report.errors.push_back(std::format("Could not put the key into {}: {}",
                                          report.program, problem));
      return;
    }
  }
  PhPackedProject made =
      phPackProject(project, project / PhFilePath::fromUtf8(assets),
                    places.files / PhExportedApp::kPack, key ? &*key : nullptr,
                    report.compressTextures);
  if (!made.error.empty())
    report.errors.push_back("Could not pack the project: " + made.error);
  report.packed = static_cast<int64_t>(made.files);
  report.loose = std::move(made.loose);
  report.compressed = static_cast<int64_t>(made.compressed);
  report.inModels = std::move(made.inModels);
}

// Last of all that is written into the folder: a signature is of what a program
// is then.
void signPrograms(const fs::path &folder, PhExportReport &report) {
  if (report.form != PhExportForm::Application)
    return;
  std::string problem;
#ifdef __APPLE__
  // Always, if by nobody in particular: a Mac runs nothing without.
  const fs::path bundle = folder / PhFilePath::fromUtf8(report.program);
  problem = phSignMacApplication(bundle, report.macSigning);
  // Else with the image it is in.
  if (problem.empty() && !report.macSigning.notary.empty() &&
      report.installerMaker.empty())
    problem = phNotarize(bundle, report.macSigning);
#else
  if (report.signer)
    problem = report.signer->sign(phUnsignedPrograms(folder));
#endif
  if (!problem.empty())
    report.errors.push_back("Could not sign the application: " + problem);
}

void makeInstaller(const fs::path &folder, PhExportReport &report) {
  if (report.installerMaker.empty())
    return;
#if defined(_WIN32)
  const PhInstaller installer{
      .app = report.app,
      .program = report.program,
      .folder = folder,
      .file = folder.parent_path() /
              PhFilePath::fromUtf8(phInstallerName(report.app)),
      .icon = report.icon,
      .signer = report.signer};
  const fs::path &made = installer.file;
  const std::string problem = phMakeInstaller(installer, report.installerMaker);
#elif defined(__APPLE__)
  const fs::path made = folder.parent_path() /
                        PhFilePath::fromUtf8(report.app.fileName() + ".dmg");
  std::string problem =
      phMakeDiskImage(folder, made, report.app.name, report.macSigning);
  if (problem.empty() && !report.macSigning.notary.empty())
    problem = phNotarize(made, report.macSigning);
#else
  const fs::path made = folder.parent_path() /
                        PhFilePath::fromUtf8(report.app.fileName() + ".tar.gz");
  std::string problem;
  std::error_code error;
  const fs::path script = folder / kPhInstallScript;
  if ((!report.icon.empty() &&
       !writeFile(folder / kPhInstallIcon, report.icon.back().bytes)) ||
      !writeFile(script, phInstallScript(report.app, report.program,
                                         !report.icon.empty())))
    problem = "what installs it could not be written";
  fs::permissions(script, fs::perms(0755), error);
  if (problem.empty())
    problem = phMakeArchive(folder, made, report.installerMaker);
#endif
  if (!problem.empty())
    report.errors.push_back(
        "The application is in its folder, but its installer could not be "
        "made: " +
        problem);
  else
    report.installer = PhFilePath::toUtf8(made);
}

// For whoever gets the folder: the licences of most of what is on asset sites
// ask that its author is named there.
void writeCredits(const fs::path &folder, PhExportReport &report) {
  const std::string credits =
      phAssetCredits(placesIn(folder, report).files / PhExportedApp::kProject);
  if (credits.empty())
    return;
  if (!writeFile(folder / PhExportedApp::kCredits, credits))
    report.errors.push_back(
        std::format("Could not write {}", PhExportedApp::kCredits));
  report.bytes += static_cast<int64_t>(credits.size());
}

void writeReport(const fs::path &folder, const PhExportReport &report) {
  toml::table root;
  const auto list = [](const std::vector<std::string> &items) {
    toml::array array;
    for (const auto &item : items)
      array.push_back(item);
    return array;
  };
  toml::array plugins;
  for (const auto &plugin : report.plugins)
    plugins.push_back(toml::table{{"id", plugin.id},
                                  {"reasons", list(plugin.reasons)},
                                  {"files", list(plugin.files)}});
  root.insert("plugins", std::move(plugins));
  root.insert("leftOut", list(report.leftOut));
  root.insert("files", list(report.files));
  root.insert("copied", list(report.copied));
  root.insert("warnings", list(report.warnings));
  root.insert("bytes", report.bytes);

  std::ostringstream text;
  text << "# Written by Phantom Studio's export. The folder runs on its "
          "own: start PhantomRuntime.\n";
  text << root;
  std::ofstream(folder / kReportFile) << text.str();
}

} // namespace

PhExportReport phPlanExport() { return plan(); }

PhExportReport phWriteExport(PhExportReport report,
                             const std::string &folderPath) {
  const PhActivity activity("Exporting the project");
  // Without a slash at its end, which would make what is to be beside it be in
  // it: its key, for one.
  fs::path folder =
      fs::absolute(PhFilePath::fromUtf8(folderPath)).lexically_normal();
  if (!folder.has_filename())
    folder = folder.parent_path();
  report.folder = PhFilePath::toUtf8(folder);
  if (!report.errors.empty() ||
      !prepareFolder(folder, PhFilePath::fromUtf8(report.project), report)) {
    report.succeeded = false;
    return report;
  }

  // The file that says it is an export comes early, so that one that failed
  // half way can be made again in the same place.
  for (auto step :
       {copyRuntime, makeApplication, copyPlugins, copyProject, copyPluginFiles,
        writeCredits, packProject, signPrograms, makeInstaller}) {
    step(folder, report);
    if (!report.errors.empty()) {
      report.succeeded = false;
      const fs::path files = placesIn(folder, report).files;
      // The copy of the project is not left lying there unprotected.
      if (std::error_code none; report.form == PhExportForm::Application &&
                                !report.protectedAssets.empty() &&
                                !fs::exists(files / PhExportedApp::kPack, none))
        fs::remove_all(files / PhExportedApp::kProject, none);
      return report;
    }
  }
  // Of the machine it was made on and for whoever made it: nothing to hand on
  // with an application.
  if (report.form == PhExportForm::Folder)
    writeReport(folder, report);
  report.succeeded = true;
  PH_LOG_INFO("Exported {} plugins and the project to {} ({} MB)",
              report.plugins.size(), report.folder, report.bytes >> 20);
  return report;
}

PhExportReport phExportProject(const std::string &folder) {
  return phWriteExport(plan(), folder);
}

std::string PhExportSettings::pluginOptions() const {
  const auto *plugins = PhEngine::instance().findSubsystem<PhPluginServer>();
  if (!plugins)
    return {};
  std::vector<std::pair<std::string, std::string>> byName;
  for (const PhPluginInfo &info : plugins->plugins())
    byName.emplace_back(info.name.empty() ? info.id : info.name, info.id);
  std::ranges::sort(byName);
  std::string options;
  for (const auto &[name, id] : byName)
    options += (options.empty() ? "" : "\n") + id + "\t" + name;
  return options;
}

PH_REGISTRATION {
  PhEnum<PhExportForm>("ExportForm")
      .module("Plugin")
      .value("Application", PhExportForm::Application)
      .value("Folder", PhExportForm::Folder);

  PhEnum<PhExportEncryption>("ExportEncryption")
      .module("Plugin")
      .value("None", PhExportEncryption::None)
      .value("KeyInProgram", PhExportEncryption::KeyInProgram)
      .value("KeyInFile", PhExportEncryption::KeyInFile);

  PhType<PhExportSettings>("ExportSettings")
      .module("Plugin")
      .base<PhSettings>()
      .constructor<>()
      .typeMeta(PhMeta::SettingsScope, "Project")
      .typeMeta(PhMeta::SettingsDomain, "Runtime")
      .typeMeta(PhMeta::Category, "Export")
      .property("form", &PhExportSettings::form)
      .meta(PhMeta::Description,
            "Application is a program of its own, under its own name, icon "
            "and settings, to give to someone. Folder is PhantomRuntime with "
            "the project beside it, to try and to look into.")
      .property("name", &PhExportSettings::name)
      .meta(PhMeta::Description,
            "What the application is called, its program and the folder its "
            "settings are in with it; the project's name when empty.")
      .property("company", &PhExportSettings::company)
      .meta(PhMeta::Description,
            "Who makes it: shown with the program, and the folder its "
            "settings are in is under this one.")
      .property("version", &PhExportSettings::version)
      .property("icon", &PhExportSettings::icon)
      .meta(PhMeta::Widget, "path")
      .meta(PhMeta::PathFilter, "Pictures (*.png *.jpg *.jpeg *.webp *.ico)")
      .meta(PhMeta::Description,
            "The application's icon: a picture, best 256 pixels wide or more "
            "(assets://icon.png), or an .ico.")
      .property("carriesOutputs", &PhExportSettings::carriesOutputs)
      .meta(PhMeta::Description,
            "The application begins with the hardware this machine has its "
            "outputs and its sound on, until the machine it runs on says "
            "otherwise.")
      .property("packs", &PhExportSettings::packs)
      .meta(PhMeta::Description,
            "The application has its project in one file. Movies, scripts and "
            "what is opened by its path stay beside it.")
      .property("encryption", &PhExportSettings::encryption)
      .meta(PhMeta::Description,
            "Whether that file is encrypted; what stays beside it is not. "
            "KeyInProgram runs anywhere as it is, and keeps out who looks "
            "into its files, not who takes the program apart. KeyInFile "
            "writes the key into a .phkey file beside the exported folder: "
            "the application runs only where it is given that.")
      .property("compressTextures", &PhExportSettings::compressTextures)
      .meta(PhMeta::Description,
            "The pictures only materials of 3D surfaces use are in that file "
            "as the GPU takes them: a quarter of the memory there, and calmer "
            "from afar. One that is to be otherwise says so itself "
            "(compression of the picture).")
      .property("remoteManagement", &PhExportSettings::remoteManagement)
      .meta(PhMeta::Description,
            "Whether a machine that runs the application may have it looked "
            "into and changed over MCP (McpSettings).")
      .property("siteSetup", &PhExportSettings::siteSetup)
      .meta(PhMeta::Description,
            "Whether whoever runs the application can set it up for the "
            "place: its screens, projector shapes, edge blends and sound, on "
            "a page that Ctrl+F10 on its window opens.")
      .property("installer", &PhExportSettings::installer)
      .meta(PhMeta::Description,
            "Whether there is one file more, beside the folder, to hand the "
            "application on in: an installer on Windows, with NSIS on this "
            "machine; a disk image on macOS; an archive with a script that "
            "installs it on Linux.")
      .property("isSigned", &PhExportSettings::isSigned)
      .meta(PhMeta::Description,
            "Whether the application and its installer are signed, with what "
            "this machine has for that (SigningSettings). On Windows and "
            "macOS.")
      .property("include", &PhExportSettings::include)
      .meta(PhMeta::OptionsMethod, "pluginOptions")
      .meta(PhMeta::Description,
            "Plugins the export ships even when the project's files do not "
            "show it needs them (a movie's video codec, a provider a script "
            "asks for by name).")
      .property("exclude", &PhExportSettings::exclude)
      .meta(PhMeta::OptionsMethod, "pluginOptions")
      .meta(PhMeta::Description,
            "Plugins the export never ships, even when it finds them used.")
      .method("pluginOptions", &PhExportSettings::pluginOptions)
      .meta(PhMeta::ReadOnly);

  PhType<PhExportPlugin>("ExportPlugin")
      .module("Plugin")
      .constructor<>()
      .property("id", &PhExportPlugin::id)
      .property("bundle", &PhExportPlugin::bundle)
      .property("reasons", &PhExportPlugin::reasons)
      .meta(PhMeta::Description, "Where it was found to be needed")
      .property("files", &PhExportPlugin::files)
      .meta(PhMeta::Description,
            "What it made in the project on this machine and needs at run "
            "time, relative to the project: shipped there");

  PhType<PhExportReport>("ExportReport")
      .module("Plugin")
      .constructor<>()
      .property("succeeded", &PhExportReport::succeeded)
      .property("project", &PhExportReport::project)
      .property("folder", &PhExportReport::folder)
      .property("form", &PhExportReport::form)
      .property("program", &PhExportReport::program)
      .meta(PhMeta::Description, "The file in the folder that is started")
      .property("plugins", &PhExportReport::plugins)
      .meta(PhMeta::Description, "The plugins shipped, and why each")
      .property("leftOut", &PhExportReport::leftOut)
      .meta(PhMeta::Description, "Installed plugins that are not shipped")
      .property("files", &PhExportReport::files)
      .meta(PhMeta::Description,
            "What plugins that are not shipped made in the project for it to "
            "run on without them, relative to the project: shipped there")
      .property("protectedAssets", &PhExportReport::protectedAssets)
      .meta(PhMeta::Description,
            "Assets whose licence asks that nobody can take them out, relative "
            "to the project: only an application that is packed and encrypted "
            "may have them")
      .property("nonCommercialAssets", &PhExportReport::nonCommercialAssets)
      .meta(PhMeta::Description,
            "Assets whose licence allows no commercial use, relative to the "
            "project")
      .property("copied", &PhExportReport::copied)
      .meta(PhMeta::Description,
            "Files from outside the project that were copied in")
      .property("installer", &PhExportReport::installer)
      .meta(PhMeta::Description, "The file that installs it, when there is one")
      .property("packed", &PhExportReport::packed)
      .meta(PhMeta::Description,
            "How many of the project's files are in its pack")
      .property("loose", &PhExportReport::loose)
      .meta(PhMeta::Description, "Those that are beside it, not encrypted")
      .property("compressed", &PhExportReport::compressed)
      .meta(PhMeta::Description,
            "How many pictures were compressed for the GPU, those of models "
            "too")
      .property("inModels", &PhExportReport::inModels)
      .meta(PhMeta::Description,
            "Files that only models were read from (their textures): in those "
            "now, and not shipped")
      .property("encryption", &PhExportReport::encryption)
      .meta(PhMeta::Description, "Where the key of the pack is")
      .property("keyFile", &PhExportReport::keyFile)
      .meta(PhMeta::Description,
            "The key to give to the machines it is to run on, when it is in a "
            "file of its own")
      .property("warnings", &PhExportReport::warnings)
      .property("errors", &PhExportReport::errors)
      .property("bytes", &PhExportReport::bytes);
}
