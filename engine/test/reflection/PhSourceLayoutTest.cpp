// Source-tree layout invariants.
//
// Graph nodes and physics components are filed into folders that mirror a
// taxonomy reflection already carries, so the folder is not a second, parallel
// classification that can drift from the one the node-creation menu shows.
// Adding a node means declaring its category; the folder follows from it.
//
// This reads the source tree rather than the built library: the fact under test
// is where a file sits, which reflection cannot see.

#include <PhMeta.hpp>
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <regex>
#include <string>
#include <vector>

namespace {

namespace fs = std::filesystem;

fs::path graphNodesDir() {
  return fs::path(PH_ENGINE_SOURCE_DIR) / "scene" / "graph" / "nodes";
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
  std::transform(category.begin(), category.end(), category.begin(),
                 [](unsigned char c) { return std::tolower(c); });
  return category;
}

} // namespace

TEST(PhSourceLayoutTest, GraphNodesSitInTheirCategoryFolder) {
  ASSERT_TRUE(fs::is_directory(graphNodesDir())) << graphNodesDir();

  std::vector<std::string> misfiled;
  std::vector<std::string> uncategorised;
  size_t checked = 0;

  for (const auto &entry : fs::recursive_directory_iterator(graphNodesDir())) {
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
      misfiled.push_back(name + ": in " + folder + "/, declares \"" + category +
                         "\"");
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
