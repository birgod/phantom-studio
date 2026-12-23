// Source-tree layout invariants.
//
// Graph nodes, commands and physics components are filed into folders that
// mirror a taxonomy reflection already carries, so the folder is not a second,
// parallel classification that can drift from the one the node-creation menu
// shows. Adding a node means declaring its category; the folder follows from
// it.
//
// This reads the source tree rather than the built library: the fact under test
// is where a file sits, which reflection cannot see.

#include "core/PhString.hpp"
#include <reflection/PhTypeInfo.hpp>
#include <reflection/PhTypeRegistry.hpp>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <map>
#include <regex>
#include <set>
#include <string>
#include <vector>

#include <gtest/gtest.h>

namespace {

namespace fs = std::filesystem;

// Most nodes are the graph's; the ones that reach into a scene sit beside the
// Graph Scene.
std::vector<fs::path> graphNodesDirs() {
  const fs::path src(PH_ENGINE_SOURCE_DIR);
  return {src / "graph" / "nodes", src / "scene" / "graph" / "nodes"};
}

// The category a registration declares, lowercased to match a folder name.
// Empty when the file declares none.
std::string declaredCategory(const fs::path &cpp) {
  std::ifstream in(cpp);
  const std::string text((std::istreambuf_iterator<char>(in)),
                         std::istreambuf_iterator<char>());
  // Custom delimiter: the pattern itself contains )" which would end a plain
  // R"(...)" early.
  static const std::regex re(R"RX(PhMeta::(?:Preset)?Category,\s*"([^"]+)")RX");
  std::smatch m;
  if (!std::regex_search(text, m, re))
    return {};
  std::string category = m[1].str();
  category = PhString::toLower(category);
  return category;
}

// Every category a file declares, lowercased, in declaration order -- a file
// may register several types.
std::vector<std::string> declaredCategories(const fs::path &cpp) {
  std::ifstream in(cpp);
  const std::string text((std::istreambuf_iterator<char>(in)),
                         std::istreambuf_iterator<char>());
  static const std::regex re(R"RX(PhMeta::Category,\s*"([^"]+)")RX");
  std::vector<std::string> categories;
  for (auto it = std::sregex_iterator(text.begin(), text.end(), re);
       it != std::sregex_iterator(); ++it) {
    std::string category = (*it)[1].str();
    category = PhString::toLower(category);
    categories.push_back(category);
  }
  return categories;
}

// Whether a file registers a reflected type.
bool registersAType(const fs::path &cpp) {
  std::ifstream in(cpp);
  const std::string text((std::istreambuf_iterator<char>(in)),
                         std::istreambuf_iterator<char>());
  return text.find("PhType<") != std::string::npos;
}

// Every module a file declares, in declaration order.
std::vector<std::string> declaredModules(const fs::path &cpp) {
  std::ifstream in(cpp);
  const std::string text((std::istreambuf_iterator<char>(in)),
                         std::istreambuf_iterator<char>());
  static const std::regex re(R"RX(\.module\("([^"]+)"\))RX");
  std::vector<std::string> modules;
  for (auto it = std::sregex_iterator(text.begin(), text.end(), re);
       it != std::sregex_iterator(); ++it)
    modules.push_back((*it)[1].str());
  return modules;
}

// Whether engine/src has a directory group by this name -- "Physics" is
// engine/src/physics.
bool isEngineGroup(const std::string &module) {
  std::string dir = module;
  dir = PhString::toLower(dir);
  return fs::is_directory(fs::path(PH_ENGINE_SOURCE_DIR) / dir);
}

} // namespace

// A module under scene/ carries the parent's name.
//
// Scene3d / SceneComposite / SceneGraph read as one family because the prefix
// says so (graph/ itself is Graph, as any group at the root is named). Dots
// would be the other way to group them, but scene/3d cannot be Scene.3d:
// neither C# nor Python lets an identifier begin with a digit, so nesting
// would reintroduce the exception it was meant to remove.
//
// The escape is a module that names another engine/src group -- the physics
// components sit under scene/3d/components/physics/ for a person's benefit
// while belonging to Physics -- and it is checked rather than listed, so
// nothing has to be added here when a group moves.
TEST(PhSourceLayoutTest, SceneModulesCarryTheSceneName) {
  const fs::path sceneDir = fs::path(PH_ENGINE_SOURCE_DIR) / "scene";
  ASSERT_TRUE(fs::is_directory(sceneDir)) << sceneDir;

  std::vector<std::string> stray;
  size_t checked = 0;

  for (const auto &entry : fs::recursive_directory_iterator(sceneDir)) {
    if (!entry.is_regular_file() || entry.path().extension() != ".cpp")
      continue;
    for (const std::string &module : declaredModules(entry.path())) {
      ++checked;
      if (module.starts_with("Scene") || isEngineGroup(module))
        continue;
      stray.push_back(fs::relative(entry.path(), sceneDir).generic_string() +
                      ": declares module \"" + module + "\"");
    }
  }

  EXPECT_GT(checked, 0u)
      << "no module declarations found -- did the tree move?";
  EXPECT_TRUE(stray.empty())
      << "modules under scene/ that neither carry the Scene name nor belong to "
         "another engine/src group:\n  "
      << [&] {
           std::string s;
           for (const auto &n : stray)
             s += n + "\n  ";
           return s;
         }();
}

// A declared hook is one something really calls, and every call is declared.
//
// The two used to be written twice and drifted: the C# API offered Component3d
// an OnLoad() that nothing ever called, so an author could implement it and
// wait forever, while the graph's process() was called and appeared in no API
// at all. The declaration is what the generated APIs and the new-script
// templates are built from -- this is what keeps it honest about the C++.
//
// By name across engine/src rather than per type: a hook is declared on the
// type that owns it and called either there or by whatever runs the script for
// it, and pinning down which file that is proved to be the part that changes.
// A name declared and never called, or called and never declared, is the
// failure worth catching either way.
TEST(PhSourceLayoutTest, DeclaredHooksAreTheHooksSomethingCalls) {
  const fs::path engineSrc(PH_ENGINE_SOURCE_DIR);
  ASSERT_TRUE(fs::is_directory(engineSrc)) << engineSrc;

  // Both forms of the call: the one an engine virtual uses when it returns
  // nothing, and phCallScriptHookFor<T>, which is what a hook the script
  // *answers* goes through.
  static const std::regex re(
      R"RX(phCallScriptHook(?:For<[^>]*>)?\(\s*(?:this,\s*)?"([^"]+)")RX");
  std::set<std::string> called;
  for (const auto &entry : fs::recursive_directory_iterator(engineSrc)) {
    if (!entry.is_regular_file() || entry.path().extension() != ".cpp")
      continue;
    std::ifstream in(entry.path());
    const std::string text((std::istreambuf_iterator<char>(in)),
                           std::istreambuf_iterator<char>());
    for (auto m = std::sregex_iterator(text.begin(), text.end(), re);
         m != std::sregex_iterator(); ++m)
      called.insert((*m)[1].str());
  }

  std::map<std::string, std::string> declared; // hook -> declaring type
  for (PhTypeInfo *type : PhTypeRegistry::allTypes()) {
    if (!type)
      continue;
    for (const PhScriptHookInfo &hook : type->scriptHooks())
      declared.emplace(hook.signature.name(), type->name());
  }

  std::vector<std::string> problems;
  for (const auto &[name, owner] : declared)
    if (!called.contains(name))
      problems.push_back(owner + " declares " + name +
                         "() and nothing calls it");
  for (const std::string &name : called)
    if (!declared.contains(name))
      problems.push_back(name +
                         "() is called but declared nowhere -- no generated "
                         "API offers it and no template starts with it");

  EXPECT_FALSE(declared.empty()) << "no hooks declared -- did they move?";
  EXPECT_FALSE(called.empty()) << "no hook calls found -- did they move?";
  EXPECT_TRUE(problems.empty()) << [&] {
    std::string s = "\n  ";
    for (const auto &p : problems)
      s += p + "\n  ";
    return s;
  }();
}

TEST(PhSourceLayoutTest, GraphNodesSitInTheirCategoryFolder) {
  std::vector<std::string> misfiled;
  std::vector<std::string> uncategorised;
  size_t checked = 0;

  for (const fs::path &dir : graphNodesDirs()) {
    ASSERT_TRUE(fs::is_directory(dir)) << dir;
    for (const auto &entry : fs::recursive_directory_iterator(dir)) {
      if (!entry.is_regular_file() || entry.path().extension() != ".cpp")
        continue;
      ++checked;
      const std::string folder = entry.path().parent_path().filename().string();
      const std::string category = declaredCategory(entry.path());
      const std::string name = entry.path().filename().string();

      if (category.empty()) {
        uncategorised.push_back(name);
        continue;
      }
      // A node directly under nodes/ has not been filed at all.
      if (folder == "nodes" || folder != category)
        misfiled.push_back(name + ": in " + folder + "/, declares \"" +
                           category + "\"");
    }
  }

  EXPECT_GT(checked, 0u) << "no graph nodes found -- did the tree move?";
  EXPECT_TRUE(uncategorised.empty())
      << "graph nodes without PhMeta::Category (the node-creation menu groups "
         "by it, and the folder follows from it):\n  "
      << [&] {
           std::string s;
           for (const auto &n : uncategorised)
             s += n + "\n  ";
           return s;
         }();
  EXPECT_TRUE(misfiled.empty())
      << "graph nodes whose folder disagrees with their declared category:\n  "
      << [&] {
           std::string s;
           for (const auto &n : misfiled)
             s += n + "\n  ";
           return s;
         }();
}

// Commands follow the graph nodes' rule: a command declares its category and
// sits in the folder of that name under command/. The root of command/ holds
// what every command needs (the base, groups, the server, making one by name),
// so a categorised command there has not been filed at all.
//
// Commands that are deliberately not reflected (they take ownership or a
// function, which a by-name call cannot hand over) carry no category to check;
// their folder is by convention.
TEST(PhSourceLayoutTest, CommandsSitInTheirCategoryFolder) {
  const fs::path commandDir = fs::path(PH_ENGINE_SOURCE_DIR) / "command";
  ASSERT_TRUE(fs::is_directory(commandDir)) << commandDir;

  std::vector<std::string> misfiled;
  std::vector<std::string> uncategorised;
  size_t checked = 0;

  for (const auto &entry : fs::recursive_directory_iterator(commandDir)) {
    if (!entry.is_regular_file() || entry.path().extension() != ".cpp" ||
        !registersAType(entry.path()))
      continue;
    const std::string name = entry.path().filename().string();
    const bool atRoot = entry.path().parent_path() == commandDir;
    const std::string folder = entry.path().parent_path().filename().string();
    const auto categories = declaredCategories(entry.path());

    if (atRoot) {
      if (!categories.empty())
        misfiled.push_back(name + ": in command/, declares \"" +
                           categories.front() + "\"");
      continue;
    }
    ++checked;
    if (categories.empty()) {
      uncategorised.push_back(name);
      continue;
    }
    for (const auto &category : categories)
      if (category != folder)
        misfiled.push_back(name + ": in " + folder + "/, declares \"" +
                           category + "\"");
  }

  const auto lines = [](const std::vector<std::string> &names) {
    std::string s;
    for (const auto &n : names)
      s += n + "\n  ";
    return s;
  };
  EXPECT_GT(checked, 0u) << "no commands found -- did the tree move?";
  EXPECT_TRUE(uncategorised.empty())
      << "commands without PhMeta::Category (the folder follows from it):\n  "
      << lines(uncategorised);
  EXPECT_TRUE(misfiled.empty())
      << "commands whose folder disagrees with their declared category:\n  "
      << lines(misfiled);
}

// The physics components were split out of components/ because they form the
// one group large enough to stand alone; keep that group whole.
TEST(PhSourceLayoutTest, PhysicsComponentsStayTogether) {
  const fs::path components =
      fs::path(PH_ENGINE_SOURCE_DIR) / "scene" / "3d" / "components";
  ASSERT_TRUE(fs::is_directory(components / "physics"));

  std::vector<std::string> strays;
  for (const auto &entry : fs::directory_iterator(components)) {
    if (!entry.is_regular_file() || entry.path().extension() != ".cpp")
      continue;
    if (declaredCategory(entry.path()) == "physics")
      strays.push_back(entry.path().filename().string());
  }

  EXPECT_TRUE(strays.empty())
      << "Physics components left outside components/physics/:\n  " << [&] {
           std::string s;
           for (const auto &n : strays)
             s += n + "\n  ";
           return s;
         }();
}

namespace {

// Files under root declaring the given PhMeta::SettingsDomain.
std::vector<std::string> filesDeclaringDomain(const fs::path &root,
                                              const std::string &domain) {
  std::vector<std::string> found;
  if (!fs::is_directory(root))
    return found;
  const std::regex re(R"RX(PhMeta::SettingsDomain,\s*")RX" + domain + "\"");
  for (const auto &entry : fs::recursive_directory_iterator(root)) {
    if (!entry.is_regular_file() || entry.path().extension() != ".cpp")
      continue;
    std::ifstream in(entry.path());
    const std::string text((std::istreambuf_iterator<char>(in)),
                           std::istreambuf_iterator<char>());
    if (std::regex_search(text, re))
      found.push_back(entry.path().filename().string());
  }
  return found;
}

std::string joined(const std::vector<std::string> &names) {
  std::string s;
  for (const auto &n : names)
    s += n + "\n  ";
  return s;
}

} // namespace

// A settings section's domain says who honours it, and that is the same
// Engine/Editor line the source tree already draws. Declaring it is therefore
// not free-form: a Runtime section must be readable with no editor present, so
// it cannot live in the editor, and an Editor section must never be something
// a headless build reads, so it cannot live in the engine. Checking the two
// against each other keeps the flag honest instead of decorative.
TEST(PhSourceLayoutTest, SettingsDomainMatchesEngineEditorSplit) {
  const auto editorInEngine =
      filesDeclaringDomain(fs::path(PH_ENGINE_SOURCE_DIR), "Editor");
  EXPECT_TRUE(editorInEngine.empty())
      << "engine sources declaring an Editor-domain section (the engine must "
         "not own settings only the GUI honours):\n  "
      << joined(editorInEngine);

  const auto runtimeInEditor =
      filesDeclaringDomain(fs::path(PH_EDITOR_SOURCE_DIR), "Runtime");
  EXPECT_TRUE(runtimeInEditor.empty())
      << "editor sources declaring a Runtime-domain section (a headless build "
         "would never see it):\n  "
      << joined(runtimeInEditor);
}

namespace {

// Every header under a group, as it is included: by its path from src/
// ("scene/3d/PhNode3d.hpp"), the only include root there is.
std::set<std::string> headerNames(const std::string &group) {
  std::set<std::string> names;
  const fs::path root = fs::path(PH_ENGINE_SOURCE_DIR) / group;
  if (!fs::is_directory(root))
    return names;
  for (const auto &entry : fs::recursive_directory_iterator(root))
    if (entry.is_regular_file() && entry.path().extension() == ".hpp")
      names.insert(entry.path()
                       .lexically_relative(PH_ENGINE_SOURCE_DIR)
                       .generic_string());
  return names;
}

// What the sources of a group include, as written.
std::set<std::string> includedNames(const std::string &group) {
  std::set<std::string> names;
  const fs::path root = fs::path(PH_ENGINE_SOURCE_DIR) / group;
  if (!fs::is_directory(root))
    return names;
  static const std::regex re(R"RX(#include\s+"([^"]+)")RX");
  for (const auto &entry : fs::recursive_directory_iterator(root)) {
    if (!entry.is_regular_file())
      continue;
    const auto ext = entry.path().extension();
    if (ext != ".hpp" && ext != ".cpp")
      continue;
    std::ifstream in(entry.path());
    const std::string text((std::istreambuf_iterator<char>(in)),
                           std::istreambuf_iterator<char>());
    for (auto it = std::sregex_iterator(text.begin(), text.end(), re);
         it != std::sregex_iterator(); ++it)
      names.insert((*it)[1].str());
  }
  return names;
}

// The headers `group` includes that belong to `forbidden`.
std::vector<std::string> crossings(const std::string &group,
                                   const std::string &forbidden) {
  const auto owned = headerNames(forbidden);
  std::vector<std::string> found;
  for (const auto &included : includedNames(group))
    if (owned.count(included))
      found.push_back(included);
  return found;
}

} // namespace

// Rendering sits in three layers, and the only thing separating them is what
// they are allowed to know:
//
//   gpu/     the SDL_GPU wrapper. Knows no technique.
//   render/  techniques and the descriptions they work from. Knows no node.
//   scene/   the node tree. Walks it, builds those descriptions, applies the
//            results.
//
// A line that crosses a layer names the folder it reaches into, but nothing
// stops it being written. It went unnoticed once already -- a material in
// resource/ ended up including scene/3d for the lighting types, which put the
// asset layer downstream of the scene tree.
//
// A technique that needs a node is not a technique, it is scene code; a gpu/
// type that needs a technique is not a wrapper. Either way the fix is to move
// the file, not to add the include.
TEST(PhSourceLayoutTest, RenderingLayersOnlyLookDownwards) {
  const auto renderIntoScene = crossings("render", "scene");
  EXPECT_TRUE(renderIntoScene.empty())
      << "render/ includes scene headers (a technique that knows the node tree "
         "belongs in scene/, and one that does not should take a plain "
         "description instead):\n  "
      << joined(renderIntoScene);

  for (const std::string &upper : {"scene", "render", "resource"}) {
    const auto fromGpu = crossings("gpu", upper);
    EXPECT_TRUE(fromGpu.empty())
        << "gpu/ includes " << upper
        << " headers (gpu/ is the SDL_GPU wrapper and is downstream of "
           "everything):\n  "
        << joined(fromGpu);
  }

  // The graph is what a Graph resource holds as much as what a Graph Scene
  // plays: knowing scenes, it would put the asset layer downstream of them
  // again, through its own headers.
  const auto graphIntoScene = crossings("graph", "scene");
  EXPECT_TRUE(graphIntoScene.empty())
      << "graph/ includes scene headers (a node that reaches into a scene "
         "belongs in scene/graph/nodes/, and whatever hosts a graph in a "
         "scene in scene/graph/):\n  "
      << joined(graphIntoScene);

  // The one that actually happened: assets must not be downstream of the
  // scene tree, or a material cannot be described without one.
  const auto resourceIntoScene = crossings("resource", "scene");
  EXPECT_TRUE(resourceIntoScene.empty())
      << "resource/ includes scene headers (an asset is authored without a "
         "scene, so its types cannot live in one):\n  "
      << joined(resourceIntoScene);
}

// Audio sits in three tiers, and as with rendering the only thing separating
// them is what each is allowed to know:
//
//   audio/dsp/     processors. Know numbers, and nothing about a device.
//   audio/device/  the sound card, the mixer, the settings. Runs the dsp.
//   audio/         the material -- a clip, a block of samples, a playhead.
//
// The rule worth testing is the one nothing enforces while writing: a line
// that crosses a tier compiles as well as one that does not.
//
// This boundary is the reason `sound/` and `audio/` were once separate
// folders. Two prefixes for one subject is a distinction nobody remembers,
// and it was already crossed twice in a single step -- a spatialised source
// and a resampling input bridge both sat on the device side while doing
// nothing but signal work. What holds the line is this test, not the spelling.
TEST(PhSourceLayoutTest, AudioLayersOnlyLookDownwards) {
  for (const std::string &upper : {"audio/device", "scene", "resource"}) {
    const auto fromDsp = crossings("audio/dsp", upper);
    EXPECT_TRUE(fromDsp.empty())
        << "audio/dsp includes " << upper
        << " headers (a processor is handed buffers and numbers; anything it "
           "has to ask for belongs to whoever calls it):\n  "
        << joined(fromDsp);
  }

  // The device layer runs a chain, so it may look down at dsp. It must not
  // look sideways at the material: a mixer pulls sources, and what a source
  // is made of is not its business.
  const auto deviceIntoScene = crossings("audio/device", "scene");
  EXPECT_TRUE(deviceIntoScene.empty())
      << "audio/device includes scene headers (the audio thread must never be "
         "able to reach a node):\n  "
      << joined(deviceIntoScene);
}

namespace {

// The resource classes a header defines (not merely names).
std::vector<std::string> definedResources(const fs::path &header) {
  std::ifstream in(header);
  const std::string text((std::istreambuf_iterator<char>(in)),
                         std::istreambuf_iterator<char>());
  static const std::regex re(
      R"RX(class\s+(?:PH_API\s+)?(Ph\w*Resource)\s*(?:final\s*)?[:{])RX");
  std::vector<std::string> names;
  for (auto it = std::sregex_iterator(text.begin(), text.end(), re);
       it != std::sregex_iterator(); ++it)
    names.push_back((*it)[1].str());
  return names;
}

} // namespace

// A resource is an asset's wrapper around work done elsewhere: a webcam
// resource names a capture (device/), a font resource a FreeType face (font/),
// a model resource an inference session (ml/). The resources sit together
// under resource/<genre>/, and the work they wrap sits in its own group and
// never looks up at them -- so a capture, a face or a session can be used
// without an asset, and the asset menu's types are all in one place.
//
// Both directions had drifted: device and body-tracker resources lived next to
// their capture code, and the FreeType face, the text layout and the primitive
// geometry lived in resource/.
TEST(PhSourceLayoutTest, ResourcesSitUnderResourceAndWrapWhatIsBelow) {
  const fs::path src(PH_ENGINE_SOURCE_DIR);
  const fs::path resources = src / "resource";

  std::vector<std::string> strays;
  std::vector<std::string> notResources;
  for (const auto &entry : fs::recursive_directory_iterator(src)) {
    if (!entry.is_regular_file() || entry.path().extension() != ".hpp")
      continue;
    const fs::path rel = fs::relative(entry.path(), src);
    const bool underResource = *rel.begin() == "resource";
    const auto defined = definedResources(entry.path());
    if (!underResource) {
      for (const auto &name : defined)
        strays.push_back(rel.generic_string() + ": " + name);
    } else if (rel.parent_path() != "resource" && defined.empty()) {
      // A genre folder holds resources; the root holds the server and refs.
      notResources.push_back(rel.generic_string());
    }
  }
  EXPECT_TRUE(strays.empty())
      << "resources outside resource/ (move them to resource/<genre>/):\n  "
      << joined(strays);
  EXPECT_TRUE(notResources.empty())
      << "headers in resource/<genre>/ that define no resource (the work a "
         "resource wraps belongs in its own group):\n  "
      << joined(notResources);

  for (const std::string &below :
       {"core", "font", "device", "cv", "ml", "video", "codec", "input",
        "serial", "calibration", "db"}) {
    const auto up = crossings(below, "resource");
    EXPECT_TRUE(up.empty())
        << below
        << "/ includes resource headers (what a resource wraps must "
           "work without the asset):\n  "
        << joined(up);
  }
}

// The editor is given its engine in one place (PhEditor::initialize, called by
// the front end that wires the two together) and everything inside it goes
// through PhEditor::engine(). A panel reaching for the singleton itself is a
// second, unwritten way in.
TEST(PhSourceLayoutTest, TheEditorReachesTheEngineThroughWhatItWasGiven) {
  const fs::path root(PH_EDITOR_SOURCE_DIR);
  ASSERT_TRUE(fs::is_directory(root));
  std::vector<std::string> found;
  for (const auto &entry : fs::recursive_directory_iterator(root)) {
    const auto extension = entry.path().extension();
    if (!entry.is_regular_file() ||
        (extension != ".cpp" && extension != ".hpp"))
      continue;
    std::ifstream in(entry.path());
    std::string line;
    while (std::getline(in, line)) {
      const auto code = line.substr(0, line.find("//"));
      if (code.find("PhEngine::instance()") != std::string::npos) {
        found.push_back(fs::relative(entry.path(), root).generic_string());
        break;
      }
    }
  }
  EXPECT_TRUE(found.empty())
      << "editor sources calling PhEngine::instance() instead of "
         "PhEditor::engine():\n  "
      << joined(found);
}

// What every other folder stands on: the object model and the values passed
// between them. An object knows that it may run a script, not what one is
// (core/PhObjectScript.hpp is the interface, scripting/ implements it), and
// that a thread owns it, not that a scene does (PhObject::affinity); an image
// knows its pixels, not the files codec/ reads them from. Including any of
// those would put everything downstream of all of them.
TEST(PhSourceLayoutTest, CoreStandsOnReflectionMathAndSimd) {
  const std::set<std::string> below = {"core", "reflection", "math", "simd"};
  const fs::path engine(PH_ENGINE_SOURCE_DIR);
  const std::regex include(R"RX(#include\s+["<]([a-z0-9_]+)/)RX");
  std::vector<std::string> found;
  for (const auto &entry : fs::recursive_directory_iterator(engine / "core")) {
    if (!entry.is_regular_file())
      continue;
    std::ifstream in(entry.path());
    std::string line;
    while (std::getline(in, line)) {
      std::smatch match;
      if (std::regex_search(line, match, include) &&
          !below.count(match[1].str()) &&
          fs::is_directory(engine / match[1].str()))
        found.push_back(entry.path().filename().string() + ": " + line);
    }
  }
  EXPECT_TRUE(found.empty())
      << "core/ including what stands on it:\n  " << joined(found);
}

// Reflection is the lowest layer: everything else describes itself through it,
// and it can be taken on its own. It includes reflection and nothing else of
// the engine's.
TEST(PhSourceLayoutTest, ReflectionStandsOnItsOwn) {
  const fs::path root = fs::path(PH_ENGINE_SOURCE_DIR) / "reflection";
  const std::regex include(R"RX(#include\s+["<]([a-z0-9_]+)/)RX");
  std::vector<std::string> found;
  for (const auto &entry : fs::recursive_directory_iterator(root)) {
    if (!entry.is_regular_file())
      continue;
    std::ifstream in(entry.path());
    std::string line;
    while (std::getline(in, line)) {
      std::smatch match;
      if (std::regex_search(line, match, include) && match[1] != "reflection" &&
          fs::is_directory(fs::path(PH_ENGINE_SOURCE_DIR) / match[1].str()))
        found.push_back(entry.path().filename().string() + ": " + line);
    }
  }
  EXPECT_TRUE(found.empty())
      << "reflection including the rest of the engine:\n  " << joined(found);
}

// A getter is named as what it answers -- `position()`, not `getPosition()` --
// so it reads as the reflected property it backs. `get` is left to lookups
// that take something to look up by: an index (`getChild(i)`) or a type
// (`getSubsystem<T>()`). What the VST3 interfaces ask for (PLUGIN_API) is named
// by them.
TEST(PhSourceLayoutTest, AGetterIsNamedAsWhatItAnswers) {
  const fs::path engine(PH_ENGINE_SOURCE_DIR);
  std::vector<fs::path> roots = {engine, fs::path(PH_EDITOR_SOURCE_DIR)};
  for (const auto &plugin :
       fs::directory_iterator(engine.parent_path().parent_path() / "plugins"))
    if (fs::is_directory(plugin.path() / "src"))
      roots.push_back(plugin.path() / "src");

  const std::regex getter(
      R"RX(\bget[A-Z]\w*\s*\(\s*\)\s*(const\s*)?(override|final|noexcept)?\s*[;{=])RX");
  std::vector<std::string> found;
  for (const fs::path &root : roots) {
    ASSERT_TRUE(fs::is_directory(root)) << root;
    for (const auto &entry : fs::recursive_directory_iterator(root)) {
      const auto extension = entry.path().extension();
      if (!entry.is_regular_file() ||
          (extension != ".hpp" && extension != ".h"))
        continue;
      std::ifstream in(entry.path());
      std::string line;
      // A template's own line, or the `requires` between it and the name.
      std::string previous, beforePrevious;
      while (std::getline(in, line)) {
        const std::string code = line.substr(0, line.find("//"));
        const bool templated =
            code.find("template") != std::string::npos ||
            previous.find("template") != std::string::npos ||
            beforePrevious.find("template") != std::string::npos;
        const bool isTheirs = code.find("PLUGIN_API") != std::string::npos;
        if (!templated && !isTheirs && std::regex_search(code, getter))
          found.push_back(entry.path().filename().string() + ": " + code);
        beforePrevious = previous;
        previous = code;
      }
    }
  }
  EXPECT_TRUE(found.empty())
      << "getters named get*() (name them as what they answer):\n  "
      << joined(found);
}

// A lookup by name or id that may come back empty is `find`: the name tells
// the caller to check. `get` is for what is there unless the caller erred (an
// index, a type).
namespace {

// The engine's, the editor's and every plugin's sources.
std::vector<fs::path> sourceRoots() {
  const fs::path engine(PH_ENGINE_SOURCE_DIR);
  std::vector<fs::path> roots = {engine, fs::path(PH_EDITOR_SOURCE_DIR)};
  for (const auto &plugin :
       fs::directory_iterator(engine.parent_path().parent_path() / "plugins"))
    if (fs::is_directory(plugin.path() / "src"))
      roots.push_back(plugin.path() / "src");
  return roots;
}

} // namespace

TEST(PhSourceLayoutTest, ALookupThatMayFindNothingIsFind) {
  const std::regex lookup(
      R"RX((\*|shared_ptr<[^;()]*>|optional<[^;()]*>)\s*get[A-Z]\w*\(\s*(const\s+)?(std::)?(string|string_view)\b)RX");
  std::vector<std::string> found;
  for (const fs::path &root : sourceRoots())
    for (const auto &entry : fs::recursive_directory_iterator(root)) {
      const auto extension = entry.path().extension();
      if (!entry.is_regular_file() ||
          (extension != ".hpp" && extension != ".h"))
        continue;
      std::ifstream in(entry.path());
      std::string line;
      while (std::getline(in, line)) {
        const std::string code = line.substr(0, line.find("//"));
        if (std::regex_search(code, lookup))
          found.push_back(entry.path().filename().string() + ": " + code);
      }
    }
  EXPECT_TRUE(found.empty())
      << "lookups by name that may find nothing, named get*:\n  "
      << joined(found);
}

// `auto *node = this->node();` hides the getter for the rest of the scope, and
// the next `node()` there does not compile.
TEST(PhSourceLayoutTest, ALocalIsNotNamedAsAGetter) {
  const std::regex hiding(R"RX(\b(\w+)\s*=\s*this->\1\()RX");
  std::vector<std::string> found;
  for (const fs::path &root : sourceRoots())
    for (const auto &entry : fs::recursive_directory_iterator(root)) {
      const auto extension = entry.path().extension();
      if (!entry.is_regular_file() ||
          (extension != ".cpp" && extension != ".hpp" && extension != ".mm"))
        continue;
      std::ifstream in(entry.path());
      std::string line;
      while (std::getline(in, line)) {
        const std::string code = line.substr(0, line.find("//"));
        if (std::regex_search(code, hiding))
          found.push_back(entry.path().filename().string() + ": " + code);
      }
    }
  EXPECT_TRUE(found.empty())
      << "locals named as the getter they are read from:\n  " << joined(found);
}

// The <cctype> classifiers answer for the process's locale: on macOS, under a
// UTF-8 one, a byte of a Japanese character is a letter with a case, so a name
// or a keyword read with them takes in half a character. isdigit and isxdigit
// are left alone: those answer the same in every locale.
TEST(PhSourceLayoutTest, LettersAreToldApartAsAscii) {
  const std::regex classifier(
      R"RX((std)?::(isalnum|isalpha|isspace|isupper|islower|ispunct|isprint|isgraph|tolower|toupper)\b|(^|[^\w:.>])(isalnum|isalpha|isspace|isupper|islower|ispunct|isprint|isgraph|tolower|toupper)\s*\()RX");
  std::vector<std::string> found;
  for (const fs::path &root : sourceRoots())
    for (const auto &entry : fs::recursive_directory_iterator(root)) {
      const auto extension = entry.path().extension();
      if (!entry.is_regular_file() ||
          (extension != ".cpp" && extension != ".hpp" && extension != ".h" &&
           extension != ".mm"))
        continue;
      std::ifstream in(entry.path());
      std::string line;
      while (std::getline(in, line)) {
        const std::string code = line.substr(0, line.find("//"));
        if (std::regex_search(code, classifier))
          found.push_back(entry.path().filename().string() + ": " + code);
      }
    }
  EXPECT_TRUE(found.empty())
      << "locale-dependent classifiers (use PhString::isAscii* / toAscii*):\n  "
      << joined(found);
}
