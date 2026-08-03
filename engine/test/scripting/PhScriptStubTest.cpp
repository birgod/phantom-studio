#include <PhModuleInfo.hpp>
#include <PhScriptStubGenerator.hpp>
#include <PhTypeInfo.hpp>
#include <PhTypeRegistry.hpp>
#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <set>
#include <sstream>
#include <string>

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
  EXPECT_TRUE(contains(core, "def isA(self"));
  // Types are annotated, not left bare.
  EXPECT_TRUE(contains(core, ": str"));
}

// Python evaluates a class statement's bases immediately, so a forward
// reference is an undefined name -- and a subclass whose base is undefined
// loses every inherited member in completion. The property has to hold for
// *every* class, not for a sampled pair: the order is a topological one, and a
// plain sort silently gets most pairs right while breaking others.
TEST(PhScriptStubTest, EveryBaseIsDeclaredBeforeItIsUsed) {
  size_t checked = 0;
  checkBaseOrder(PhScriptStubGenerator::generatePython(), "__init__", checked);
  for (PhModuleInfo *module : PhTypeRegistry::getAllModules()) {
    if (!module || module->getName().empty())
      continue;
    checkBaseOrder(
        PhScriptStubGenerator::generatePythonModule(module->getName()),
        module->getName(), checked);
  }

  // A run that checked nothing would pass vacuously.
  EXPECT_GT(checked, 50u);
}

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
    command << "python3 -c \"import py_compile,sys; "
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
  EXPECT_TRUE(contains(scene3d, "from PhantomEngine.Scene import PhScene"));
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
  EXPECT_TRUE(
      contains(math, "from typing import Any, Literal, TypeVar, overload"));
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
      contains(stub, "def getSubsystem(self, typeName: type[_T]) -> _T"))
      << stub;
  EXPECT_TRUE(contains(stub, "_T = TypeVar(\"_T\")"));
  EXPECT_TRUE(contains(stub,
                       "def getSubsystem(self, typeName: "
                       "Literal[\"ResourceServer\"]) -> PhResourceServer"))
      << stub;
  // The type it names is imported, or it would be an undefined name.
  EXPECT_TRUE(contains(stub, "from PhantomEngine.Resource import"));
  EXPECT_TRUE(contains(stub, "PhResourceServer"));
  // ...and a name computed at runtime still type-checks.
  EXPECT_TRUE(contains(stub, "def getSubsystem(self, typeName: str) -> Any"));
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
