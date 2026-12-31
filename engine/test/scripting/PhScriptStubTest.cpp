#include <reflection/PhModuleInfo.hpp>
#include <reflection/PhTypeInfo.hpp>
#include <reflection/PhTypeRegistry.hpp>
#include <scripting/PhScriptNaming.hpp>
#include <scripting/PhScriptStubGenerator.hpp>
#include <scripting/PhScriptType.hpp>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <set>
#include <sstream>
#include <string>

#include <gtest/gtest.h>

// The stubs are what gives a script author completion, so what matters is that
// they parse and that they describe the engine as it actually is.
namespace {

bool contains(const std::string &haystack, const std::string &needle) {
  return haystack.find(needle) != std::string::npos;
}

std::string trimmed(std::string text) {
  const size_t start = text.find_first_not_of(" \t");
  if (start == std::string::npos)
    return {};
  return text.substr(start, text.find_last_not_of(" \t") - start + 1);
}

// Every base a stub names has to be a name that stub has: either declared
// above, or imported at the top from the module that declares it.
void checkBaseOrder(const std::string &stub, const std::string &where,
                    size_t &checked) {
  std::set<std::string> declared;
  std::istringstream stream(stub);
  for (std::string line; std::getline(stream, line);) {
    if (line.starts_with("from ")) {
      const size_t import = line.find(" import ");
      if (import == std::string::npos)
        continue;
      std::istringstream names(line.substr(import + 8));
      for (std::string name; std::getline(names, name, ',');) {
        name = trimmed(name);
        if (const size_t as = name.find(" as "); as != std::string::npos)
          name = name.substr(0, as);
        declared.insert(name);
      }
      continue;
    }
    if (!line.starts_with("class "))
      continue;

    const size_t open = line.find('(');
    const std::string name =
        line.substr(6, (open == std::string::npos ? line.find(':') : open) - 6);

    if (open != std::string::npos) {
      const size_t close = line.find(')', open);
      std::istringstream bases(line.substr(open + 1, close - open - 1));
      for (std::string base; std::getline(bases, base, ',');) {
        base = trimmed(base);
        if (base.empty() || base == "IntEnum")
          continue;
        EXPECT_TRUE(declared.contains(base))
            << where << ": class " << name << " uses base " << base
            << " before it is declared";
        ++checked;
      }
    }
    declared.insert(name);
  }
}

} // namespace

TEST(PhScriptStubTest, DescribesReflectedClasses) {
  const std::string core = PhScriptStubGenerator::generatePythonModule("Core");

  EXPECT_TRUE(contains(core, "from typing import Any"));
  // A class every build has, with a property and a method from PhObject.
  EXPECT_TRUE(contains(core, "class PhObject"));
  EXPECT_TRUE(contains(core, "def is_instance_of(self"));
  // What a script declares a signal as, and hears the engine's through.
  EXPECT_TRUE(contains(core, "class PhSignal[*E]:"));
  EXPECT_TRUE(contains(PhScriptStubGenerator::generatePythonModule("Command"),
                       "def history_changed(self) -> "
                       "PhSignal[PhHistoryChangedEvent]: ..."));
  EXPECT_TRUE(contains(PhScriptStubGenerator::generatePython(), "def signal("));
  // Types are annotated, not left bare.
  EXPECT_TRUE(contains(core, ": str"));
}

// A member annotated `Off: int` is no member to a type checker: mypy calls the
// enum empty, and every `Kind.Off` a script writes is then an error.
TEST(PhScriptStubTest, AnEnumsMembersHaveTheirValues) {
  const std::string reflection =
      PhScriptStubGenerator::generatePythonModule("Reflection");
  EXPECT_TRUE(contains(reflection, "class PhTypeKind(IntEnum):\n"
                                   "    Primitive = 0\n"
                                   "    Class = 1\n"
                                   "    Enum = 2\n"
                                   "    Container = 3\n"))
      << reflection;
}

// Python evaluates a class statement's bases immediately, so a forward
// reference is an undefined name -- and a subclass whose base is undefined
// loses every inherited member in completion. The property has to hold for
// *every* class, not for a sampled pair: the order is a topological one, and a
// plain sort silently gets most pairs right while breaking others.
TEST(PhScriptStubTest, EveryBaseIsDeclaredBeforeItIsUsed) {
  size_t checked = 0;
  checkBaseOrder(PhScriptStubGenerator::generatePython(), "__init__", checked);
  for (PhModuleInfo *module : PhTypeRegistry::allModules()) {
    if (!module || module->name().empty())
      continue;
    checkBaseOrder(PhScriptStubGenerator::generatePythonModule(module->name()),
                   module->name(), checked);
  }

  // A run that checked nothing would pass vacuously.
  EXPECT_GT(checked, 50u);
}

// The interpreter the build found, where it found one (ph_test_use_python).
// The first python3 on the path may be too old to read what the stubs are
// written in: they use the type parameter syntax of Python 3.12, and macOS
// ships 3.9.
#ifndef PH_TEST_PYTHON
#define PH_TEST_PYTHON "python3"
#endif

TEST(PhScriptStubTest, IsValidPython) {
  const auto root =
      std::filesystem::temp_directory_path() / "phantom-stub-test";
  std::filesystem::remove_all(root);
  ASSERT_TRUE(PhScriptStubGenerator::writePython(root.string()));

  // Compiling every file is the only honest check that the generator emits
  // Python and not just plausible-looking text.
  const std::string package =
      PhScriptStubGenerator::pythonStubPath(root.string());
  int failures = 0;
  for (const auto &entry :
       std::filesystem::recursive_directory_iterator(package)) {
    if (entry.path().extension() != ".pyi")
      continue;
    std::ostringstream command;
    command << PH_TEST_PYTHON << " -c \"import py_compile,sys; "
            << "py_compile.compile(sys.argv[1], doraise=True)\" \""
            << entry.path().string() << "\" 2>&1";
    if (std::system(command.str().c_str()) != 0) {
      ++failures;
      ADD_FAILURE() << "not valid Python: " << entry.path().string();
    }
  }
  EXPECT_EQ(failures, 0);

  std::filesystem::remove_all(root);
}

// A script that is right has to check clean -- and one that is wrong must not,
// or the stubs say nothing. Nor may the stubs be wrong themselves, which a
// checker told to leave them alone keeps to itself.
TEST(PhScriptStubTest, AScriptChecksCleanWithMypyAndAMistakeDoesNot) {
  if (std::system(PH_TEST_PYTHON " -m mypy --version > /dev/null 2>&1") != 0)
    GTEST_SKIP() << "mypy is not installed for " PH_TEST_PYTHON;
  namespace fs = std::filesystem;
  const fs::path root = fs::temp_directory_path() / "phantom-stub-mypy";
  fs::remove_all(root);
  ASSERT_TRUE(PhScriptStubGenerator::writePython(root.string()));
  const fs::path stubs =
      fs::path(PhScriptStubGenerator::pythonStubPath(root.string()))
          .parent_path();

  const auto check = [&](const std::string &name, const std::string &body) {
    const fs::path script = root / (name + ".py");
    std::ofstream(script) << "from PhantomEngine import export, signal\n"
                             "from PhantomEngine.Core import PhColor, "
                             "PhSignal\n"
                             "from PhantomEngine.Reflection import "
                             "PhTypeKind\n"
                             "from PhantomEngine.Scene3d import "
                             "PhComponent3d\n\n"
                             "class Jumper(PhComponent3d):\n"
                             "    height: float = export(1.0, min=0.0)\n"
                             "    landed: PhSignal[float] = signal()\n"
                             "    tint: PhColor = PhColor(255, 128, 0)\n\n"
                             "    def jump(self) -> None:\n"
                          << body;
    const std::string command =
        "cd \"" + root.string() + "\" && MYPYPATH=\"" + stubs.string() +
        "\" " PH_TEST_PYTHON " -m mypy --no-incremental --strict "
        "--cache-dir=/dev/null " +
        name + ".py > " + name + ".log 2>&1";
    const bool clean = std::system(command.c_str()) == 0;
    std::ifstream log(root / (name + ".log"));
    return std::pair{clean, std::string(std::istreambuf_iterator<char>(log),
                                        std::istreambuf_iterator<char>())};
  };

  const std::string right = "        self.landed.emit(self.height * 2.0)\n"
                            "        kind: int = PhTypeKind.Class\n"
                            "        print(kind, self.tint.r, "
                            "self.is_instance_of(\"Node\"))\n";
  const auto [clean, said] = check("good", right);
  EXPECT_TRUE(clean) << said;

  const auto [wrongIsClean, wrongSaid] =
      check("bad", "        self.landed.emit(\"fast\")\n"
                   "        print(PhTypeKind.Missing)\n");
  EXPECT_FALSE(wrongIsClean) << wrongSaid;
  EXPECT_TRUE(contains(wrongSaid, "bad.py:13")) << wrongSaid;
  EXPECT_TRUE(contains(wrongSaid, "has no attribute \"Missing\"")) << wrongSaid;

  const std::string leave = "# mypy: ignore-errors\n";
  for (const auto &entry : fs::recursive_directory_iterator(stubs)) {
    if (entry.path().extension() != ".pyi")
      continue;
    std::string text;
    {
      std::ifstream in(entry.path());
      text.assign(std::istreambuf_iterator<char>(in), {});
    }
    const size_t at = text.find(leave);
    ASSERT_NE(at, std::string::npos) << entry.path();
    std::ofstream(entry.path()) << text.erase(at, leave.size());
  }
  const std::string stubsSaid = check("stubs", right).second;
  EXPECT_TRUE(contains(stubsSaid, "checked 1 source file") ||
              contains(stubsSaid, "Success"))
      << stubsSaid;
  std::istringstream lines(stubsSaid);
  for (std::string line; std::getline(lines, line);)
    EXPECT_TRUE(!contains(line, ": error: ") ||
                contains(line, "[performance-limit]"))
        << line;

  fs::remove_all(root);
}

// What a module's annotations name from another module is imported, or it is
// an undefined name there.
TEST(PhScriptStubTest, ATypeFromAnotherModuleIsImportedWhereItIsNamed) {
  const std::string render =
      PhScriptStubGenerator::generatePythonModule("Render");
  std::istringstream lines(render);
  bool imported = false;
  for (std::string line; std::getline(lines, line);)
    if (line.starts_with("from PhantomEngine.Core import ") &&
        contains(line, "PhColor"))
      imported = true;
  EXPECT_TRUE(imported) << render;
}

// Python takes an int where a float is asked for: an int overload after a
// float one of the same shape is never reached, which a checker reports.
TEST(PhScriptStubTest, AnIntOverloadComesBeforeTheFloatOne) {
  const std::string core = PhScriptStubGenerator::generatePythonModule("Core");
  const size_t color = core.find("class PhColor:");
  ASSERT_NE(color, std::string::npos);
  const size_t ints = core.find("arg0: int, arg1: int, arg2: int)", color);
  const size_t floats =
      core.find("arg0: float, arg1: float, arg2: float)", color);
  ASSERT_NE(ints, std::string::npos);
  ASSERT_NE(floats, std::string::npos);
  EXPECT_LT(ints, floats);
}

// The stub has to describe the runtime shape, not a convenient flattening of
// it: constants live on their module, so completion must offer
// PhantomEngine.Math.PI and not PhantomEngine.PI.
TEST(PhScriptStubTest, ModulesAreSubmodulesJustLikeAtRuntime) {
  const auto root = std::filesystem::temp_directory_path() / "phantom-stub-mod";
  std::filesystem::remove_all(root);
  ASSERT_TRUE(PhScriptStubGenerator::writePython(root.string()));

  const std::filesystem::path package(
      PhScriptStubGenerator::pythonStubPath(root.string()));
  ASSERT_TRUE(std::filesystem::exists(package / "__init__.pyi"));
  ASSERT_TRUE(std::filesystem::exists(package / "Math.pyi"));

  const auto read = [](const std::filesystem::path &path) {
    std::ifstream file(path);
    std::ostringstream out;
    out << file.rdbuf();
    return out.str();
  };

  const std::string init = read(package / "__init__.pyi");
  EXPECT_TRUE(contains(init, "from . import Math as Math"));
  // The root declares no type that belongs to a module, and no constant:
  // neither is there at runtime, and a stub that offered them would have
  // completion write imports the binding rejects.
  EXPECT_FALSE(contains(init, "class PhComponent3d"));
  EXPECT_FALSE(contains(init, "class PhVector3f"));
  EXPECT_FALSE(contains(init, "\nPI:"));

  const std::string math = read(package / "Math.pyi");
  EXPECT_TRUE(contains(math, "PI: float"));
  EXPECT_TRUE(contains(math, "def deg2rad("));
  // The module declares its own types, under the name the binding placed them
  // under -- which carries the vendor prefix.
  EXPECT_TRUE(contains(math, "class PhVector3f"));
  EXPECT_FALSE(contains(math, "class Vector3f"));

  // A type named after its own module is an ordinary declaration: the module
  // is Scene3d and the type in it is PhScene3d.
  ASSERT_TRUE(std::filesystem::exists(package / "Scene3d.pyi"));
  const std::string scene3d = read(package / "Scene3d.pyi");
  EXPECT_TRUE(contains(scene3d, "class PhScene3d"));
  // A base from another module is named, not redeclared, and imported without
  // `as` so it does not become a second place to import PhScene from.
  const auto importLine = [&](const std::string &module) {
    const std::string head = "from " + module + " import ";
    const size_t at = scene3d.find(head);
    return at == std::string::npos
               ? std::string()
               : scene3d.substr(at + head.size(),
                                scene3d.find('\n', at) - at - head.size());
  };
  const std::string fromScene = importLine("PhantomEngine.Scene");
  EXPECT_TRUE(fromScene == "PhScene" || fromScene.starts_with("PhScene, ") ||
              fromScene.ends_with(", PhScene") ||
              fromScene.find(", PhScene, ") != std::string::npos)
      << fromScene;
  EXPECT_FALSE(contains(scene3d, "as PhScene"));
  EXPECT_FALSE(contains(scene3d, "class PhScene:"));

  std::filesystem::remove_all(root);
}

// A value has to be constructible in a way a type checker accepts. Python has
// no implicit conversion, so `vec: PhVector2f = [1.0, 2.0]` cannot be made to
// check out -- the constructor call is the form that can, and a class that
// declares no __init__ reads as taking no arguments.
TEST(PhScriptStubTest, ValuesCanBeConstructedInAWayAcheckerAccepts) {
  const std::string math = PhScriptStubGenerator::generatePythonModule("Math");
  EXPECT_TRUE(contains(math, "def __init__(self, x: float, y: float) -> None"))
      << "PhVector2f(1.0, 2.0) would not check out";
  // More than one shape is more than one overload.
  EXPECT_TRUE(contains(math, "@overload"));
  EXPECT_TRUE(contains(
      math, "from typing import Any, Callable, Literal, TypeVar, overload"));
}

// getSubsystem("ResourceServer") hands back a ResourceServer, and the engine
// has always behaved that way -- but the signature says PhVariant, so a script
// author was told nothing: no completion on the result, and no way to know
// which names are even valid. One overload per name says both.
TEST(PhScriptStubTest, AMethodThatPicksItsReturnTypeByNameSaysWhichNames) {
  // PhantomEngine declares no module -- it is what the modules hang off, not
  // one of them -- so it is written into the package root, which is where `from
  // PhantomEngine import PhEngine` looks.
  const std::string stub = PhScriptStubGenerator::generatePython();

  // The class itself, which needs no overload per name.
  EXPECT_TRUE(
      contains(stub, "def get_subsystem(self, type_name: type[_T]) -> _T"))
      << stub;
  EXPECT_TRUE(contains(stub, "_T = TypeVar(\"_T\")"));
  EXPECT_TRUE(contains(stub,
                       "def get_subsystem(self, type_name: "
                       "Literal[\"ResourceServer\"]) -> PhResourceServer"))
      << stub;
  // The type it names is imported, or it would be an undefined name.
  EXPECT_TRUE(contains(stub, "from PhantomEngine.Resource import"));
  EXPECT_TRUE(contains(stub, "PhResourceServer"));
  // ...and a name computed at runtime still type-checks.
  EXPECT_TRUE(contains(stub, "def get_subsystem(self, type_name: str) -> Any"));
  EXPECT_TRUE(
      contains(stub, "from typing import Any, Literal, TypeVar, overload"));
}

TEST(PhScriptStubTest, WritesWhereTheToolingLooks) {
  const auto root = std::filesystem::temp_directory_path() / "phantom-stub-out";
  std::filesystem::remove_all(root);

  ASSERT_TRUE(PhScriptStubGenerator::writePython(root.string()));

  const std::string path = PhScriptStubGenerator::pythonStubPath(root.string());
  EXPECT_TRUE(std::filesystem::exists(path));
  // Machine-managed state, not part of the asset tree.
  EXPECT_TRUE(contains(path, ".phantom"));

  std::filesystem::remove_all(root);
}

namespace {

// Writing the API again over itself, as every launch does. What did not change
// keeps its time: the C# and Rust projects call themselves up to date by
// comparing their inputs' times with the build's, so a file rewritten with the
// same bytes is a full compile at every start. And what this pass did not write
// -- a module whose plugin is gone -- is gone too, or it would keep compiling.
void expectRewritesOnlyWhatChanged(const std::filesystem::path &directory,
                                   const std::filesystem::path &kept,
                                   const std::string &stale,
                                   const std::function<bool()> &write) {
  namespace fs = std::filesystem;
  ASSERT_TRUE(write());
  ASSERT_TRUE(fs::exists(kept)) << kept;

  const auto before = fs::last_write_time(kept) - std::chrono::hours(1);
  fs::last_write_time(kept, before);
  fs::create_directories(directory / "Gone");
  std::ofstream(directory / stale) << "left by a plugin that is not loaded";
  std::ofstream(directory / "Gone" / stale) << "nor this";

  ASSERT_TRUE(write());
  EXPECT_EQ(fs::last_write_time(kept), before)
      << kept << " was rewritten with what it already held";
  EXPECT_FALSE(fs::exists(directory / stale));
  EXPECT_FALSE(fs::exists(directory / "Gone"));
}

} // namespace

TEST(PhScriptStubTest, WritingTheCSharpApiAgainRewritesOnlyWhatChanged) {
  const auto root = std::filesystem::temp_directory_path() / "phantom-stub-cs";
  std::filesystem::remove_all(root);
  const std::filesystem::path api =
      PhScriptStubGenerator::csharpApiPath(root.string());
  expectRewritesOnlyWhatChanged(api, api / "Math.g.cs", "Gone.g.cs", [&] {
    return PhScriptStubGenerator::writeCSharp(root.string());
  });
  std::filesystem::remove_all(root);
}

TEST(PhScriptStubTest, WritingTheRustApiAgainRewritesOnlyWhatChanged) {
  const auto root = std::filesystem::temp_directory_path() / "phantom-stub-rs";
  std::filesystem::remove_all(root);
  const std::filesystem::path api =
      PhScriptStubGenerator::rustApiPath(root.string());
  expectRewritesOnlyWhatChanged(api, api / "src" / "math.rs", "gone.rs", [&] {
    return PhScriptStubGenerator::writeRust(root.string(), "/phantom");
  });
  std::filesystem::remove_all(root);
}

TEST(PhScriptStubTest, WritingThePythonStubsAgainRewritesOnlyWhatChanged) {
  const auto root = std::filesystem::temp_directory_path() / "phantom-stub-py";
  std::filesystem::remove_all(root);
  const std::filesystem::path package =
      PhScriptStubGenerator::pythonStubPath(root.string());
  expectRewritesOnlyWhatChanged(package, package / "Math.pyi", "Gone.pyi", [&] {
    return PhScriptStubGenerator::writePython(root.string());
  });
  std::filesystem::remove_all(root);
}

// The C# half declares the lifecycle a script may implement, and it declares
// exactly the extension points the engine offers.
//
// This used to be a table written out by hand in the generator, which knew
// about Component3d and LayerComponent and had never heard of GraphNode -- so
// the generated PhGraphNode had a protected constructor and no hooks, and a C#
// script could not extend it at all. The registry says now, and this checks
// that what it said arrives.
TEST(PhScriptStubTest, EveryScriptableBaseIsExtendableFromCSharp) {
  size_t checked = 0;
  for (const std::string &base : PhScriptType::allowedBaseTypes()) {
    PhTypeInfo *type = PhTypeRegistry::findType(base);
    ASSERT_NE(type, nullptr) << base;
    PhModuleInfo *module = type->module();
    ASSERT_NE(module, nullptr) << base;

    // Extendable: a script's `: PhX` needs a constructor it can reach.
    const std::string stub =
        PhScriptStubGenerator::generateCSharpModule(module->name());
    EXPECT_TRUE(contains(stub, "public Ph" + base + "() { }"))
        << base << " has no constructor a script can call:\n"
        << stub;
    ++checked;
  }
  EXPECT_GT(checked, 0u) << "no scriptable bases at all";
}

// A hook is declared once, on the type that owns it, and inherited by the rest.
//
// The generator used to keep its own list of which types a script may extend
// and what each could implement -- a list that had never heard of GraphNode, so
// the generated PhGraphNode had a protected constructor and no hooks and could
// not be extended from C# at all. Now the types say, and this checks that what
// they said arrives where it belongs: on the declaring type, and on no other,
// because a subclass repeating one hides it.
TEST(PhScriptStubTest, AHookIsDeclaredOnTheTypeThatOwnsIt) {
  size_t checked = 0;
  for (PhTypeInfo *type : PhTypeRegistry::allTypes()) {
    if (!type || type->scriptHooks().empty())
      continue;
    PhModuleInfo *module = type->module();
    if (!module)
      continue;
    const std::string stub =
        PhScriptStubGenerator::generateCSharpModule(module->name());

    for (const PhScriptHookInfo &hook : type->scriptHooks()) {
      const std::string name =
          PhScriptNaming::pascalCase(hook.signature.name());
      EXPECT_TRUE(contains(stub, " " + name + "("))
          << type->name() << " is missing hook " << name << ":\n"
          << stub;
      ++checked;
    }
  }
  EXPECT_GT(checked, 0u) << "no hooks declared at all -- did they move?";
}
