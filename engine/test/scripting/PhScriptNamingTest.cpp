#include <core/PhString.hpp>
#include <reflection/PhModuleInfo.hpp>
#include <reflection/PhPropertyInfo.hpp>
#include <reflection/PhTypeInfo.hpp>
#include <reflection/PhTypeRegistry.hpp>
#include <scripting/PhScriptNaming.hpp>

#include <algorithm>
#include <clocale>
#include <map>
#include <set>
#include <string>
#include <vector>

#include <gtest/gtest.h>

// What a reflected name looks like in each language.
//
// The conversion is not decorative: the binding exposes a member under the
// converted name, the stub describes it under that name, and the lookup that
// finds it again has to agree with both. Getting a run of capitals wrong turns
// toRGBA8 into to_r_g_b_a8, which is a name nobody would guess and a member
// nobody would find.
namespace {

using PhScriptNaming::pascalCase;
using PhScriptNaming::snakeCase;

TEST(PhScriptNamingTest, PythonSpellsMembersWithUnderscores) {
  EXPECT_EQ(snakeCase("getNode"), "get_node");
  EXPECT_EQ(snakeCase("onUpdate"), "on_update");
  EXPECT_EQ(snakeCase("deltaTime"), "delta_time");
  EXPECT_EQ(snakeCase("collectObjects"), "collect_objects");
  // Already snake, or a single word: unchanged.
  EXPECT_EQ(snakeCase("load"), "load");
  EXPECT_EQ(snakeCase("on_update"), "on_update");
}

TEST(PhScriptNamingTest, ARunOfCapitalsIsOneWord) {
  // The case this test exists for.
  EXPECT_EQ(snakeCase("toRGBA8"), "to_rgba8");
  EXPECT_EQ(snakeCase("getAIServer"), "get_ai_server");
  // A digit belongs to the word it follows, so 3d does not become 3_d.
  EXPECT_EQ(snakeCase("toIso8601"), "to_iso8601");
  EXPECT_EQ(snakeCase("render3d"), "render3d");
  EXPECT_EQ(snakeCase("hasFileImporter3d"), "has_file_importer3d");
}

TEST(PhScriptNamingTest, CSharpSpellsMembersInPascal) {
  EXPECT_EQ(pascalCase("getNode"), "GetNode");
  // The engine's hooks are historically snake; both spellings arrive at the
  // same C# member.
  EXPECT_EQ(pascalCase("on_update"), "OnUpdate");
  EXPECT_EQ(pascalCase("onUpdate"), "OnUpdate");
}

// The class a new script declares, from the name its asset was given. One rule
// for both templates and for the editor's "is this name free" check -- a second
// copy would clear a name the file then fails to register under.
TEST(PhScriptNamingTest, AnAssetNameBecomesAClassName) {
  EXPECT_EQ(PhScriptNaming::classIdentifier("NewScript"), "NewScript");
  EXPECT_EQ(PhScriptNaming::classIdentifier("New Script"), "NewScript");
  EXPECT_EQ(PhScriptNaming::classIdentifier("my-graph node"), "MyGraphNode");
  // No language lets a name start with a digit, and an empty name is not one.
  EXPECT_EQ(PhScriptNaming::classIdentifier("3d Spinner"), "_3dSpinner");
  EXPECT_EQ(PhScriptNaming::classIdentifier("   "), "_");
}

// Half a character is no identifier. In a UTF-8 locale -- what Qt sets -- a
// byte of one is a letter to macOS's std::isalnum.
TEST(PhScriptNamingTest, AJapaneseNameIsNotCutInItsMiddle) {
  std::setlocale(LC_CTYPE, "en_US.UTF-8");
  EXPECT_EQ(PhScriptNaming::classIdentifier("動き Mover"), "Mover");
  EXPECT_EQ(PhScriptNaming::classIdentifier("動き"), "_");
  EXPECT_EQ(snakeCase("onÉté"), "onÉté");
  EXPECT_EQ(PhString::toLower("É動きA"), "É動きa");
  EXPECT_EQ(PhString::toUpper("é動きa"), "é動きA");
  std::setlocale(LC_CTYPE, "C");
}

// Two engine names must never land on one Python name: the second would
// silently shadow the first, and a script calling it would reach the wrong
// member with no error anywhere.
// A property and a method of one name collide too: C# and Rust keep the first.
TEST(PhScriptNamingTest, NoTwoReflectedNamesCollide) {
  // Names the Python binding adds to every class itself. They are the generic
  // escape hatches. A collision means whichever is written last wins and the
  // other becomes unreachable, so they are checked alongside the reflected
  // ones.
  //
  // The two that do collide are deliberate: the helper takes the name a script
  // wrote (`type_name`) where the reflected member looks up the engine's own,
  // and the helper is bound in the same shape as the member it stands in for.
  // Listed so that a third cannot appear unnoticed.
  static const std::set<std::string> bindingHelpers = {
      "call",
      "get_property",
      "set_property",
  };
  static const std::set<std::string> knownShadowed = {
      "getProperty",
      "setProperty",
  };

  std::map<std::string, std::vector<std::string>> byPythonName;
  size_t checked = 0;

  for (PhTypeInfo *type : PhTypeRegistry::allTypes()) {
    if (!type)
      continue;
    // Per type, because shadowing is only possible within one namespace.
    std::map<std::string, std::vector<std::string>> here;
    for (const PhPropertyInfo &property : type->properties()) {
      if (knownShadowed.contains(property.name()))
        continue;
      here[snakeCase(property.name())].push_back("property " + property.name());
    }
    for (const PhMethodInfo &method : type->methods()) {
      if (knownShadowed.contains(method.name()))
        continue;
      here[snakeCase(method.name())].push_back("method " + method.name());
    }

    for (const auto &[python, engine] : here)
      if (bindingHelpers.contains(python))
        byPythonName[type->name() + "." + python] = {
            engine.front(), "(shadows a binding helper)"};

    for (auto &[python, engine] : here) {
      ++checked;
      // Overloads share a name legitimately -- they are one member.
      std::vector<std::string> distinct = engine;
      std::ranges::sort(distinct);
      distinct.erase(std::unique(distinct.begin(), distinct.end()),
                     distinct.end());
      if (distinct.size() > 1)
        byPythonName[type->name() + "." + python] = distinct;
    }
  }

  EXPECT_GT(checked, 0u) << "no reflected members found -- did the registry "
                            "fail to populate?";
  EXPECT_TRUE(byPythonName.empty()) << [&] {
    std::string s = "\n  ";
    for (const auto &[python, engine] : byPythonName) {
      s += python + " <- ";
      for (const auto &name : engine)
        s += name + " ";
      s += "\n  ";
    }
    return s;
  }();
}

} // namespace
