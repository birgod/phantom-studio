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

} // namespace

TEST(PhScriptStubTest, DescribesReflectedClasses) {
  const std::string stubs = PhScriptStubGenerator::generatePython();

  EXPECT_TRUE(contains(stubs, "from typing import Any"));
  // A class every build has, with a property and a method from PhObject.
  EXPECT_TRUE(contains(stubs, "class PhObject"));
  EXPECT_TRUE(contains(stubs, "def isA(self"));
  // Types are annotated, not left bare.
  EXPECT_TRUE(contains(stubs, ": str"));
}

// Python evaluates a class statement's bases immediately, so a forward
// reference is an undefined name -- and a subclass whose base is undefined
// loses every inherited member in completion. The property has to hold for
// *every* class, not for a sampled pair: the order is a topological one, and a
// plain sort silently gets most pairs right while breaking others.
TEST(PhScriptStubTest, EveryBaseIsDeclaredBeforeItIsUsed) {
  const std::string stubs = PhScriptStubGenerator::generatePython();

  std::set<std::string> declared;
  std::istringstream stream(stubs);
  size_t checked = 0;
  for (std::string line; std::getline(stream, line);) {
    if (!line.starts_with("class "))
      continue;

    const size_t open = line.find('(');
    const std::string name =
        line.substr(6, (open == std::string::npos ? line.find(':') : open) - 6);

    if (open != std::string::npos) {
      const size_t close = line.find(')', open);
      std::string bases = line.substr(open + 1, close - open - 1);
      std::istringstream baseStream(bases);
      for (std::string base; std::getline(baseStream, base, ',');) {
        const size_t start = base.find_first_not_of(" \t");
        if (start == std::string::npos)
          continue;
        base = base.substr(start, base.find_last_not_of(" \t") - start + 1);
        if (base == "IntEnum")
          continue;
        EXPECT_TRUE(declared.contains(base))
            << "class " << name << " uses base " << base
            << " before it is declared";
        ++checked;
      }
    }
    declared.insert(name);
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
// it: constants live on their module, so completion must offer PhEngine.Math.PI
// and not PhEngine.PI.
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
  // Classes are flat on PhEngine, matching bindAllTypes.
  EXPECT_TRUE(contains(init, "class PhComponent3d"));
  EXPECT_TRUE(contains(init, "from . import Math as Math"));
  // ...and constants are not, because at runtime they are not.
  EXPECT_FALSE(contains(init, "\nPI:"));

  const std::string math = read(package / "Math.pyi");
  EXPECT_TRUE(contains(math, "PI: float"));
  EXPECT_TRUE(contains(math, "def deg2rad("));
  // ...and the module re-exports its own types under the name the binding
  // placed them under. Naming the reflected type here re-exports something the
  // package does not declare, and an editor answers that with no completion at
  // all -- which is how the qualified import a script writes stops working.
  EXPECT_TRUE(contains(math, "from PhEngine import PhVector3f as PhVector3f"));
  EXPECT_FALSE(contains(math, "import Vector3f as Vector3f"));

  // A type named after its own module used to need a stand-in class here,
  // because at the root the module owned that name. With the prefix it is an
  // ordinary re-export: the module is Scene3d and the type in it is PhScene3d.
  ASSERT_TRUE(std::filesystem::exists(package / "Scene3d.pyi"));
  const std::string scene3d = read(package / "Scene3d.pyi");
  EXPECT_TRUE(contains(scene3d, "from PhEngine import PhScene3d as PhScene3d"));
  EXPECT_FALSE(contains(scene3d, "class Scene3d:"));

  std::filesystem::remove_all(root);
}

// A value has to be constructible in a way a type checker accepts. Python has
// no implicit conversion, so `vec: PhVector2f = [1.0, 2.0]` cannot be made to
// check out -- the constructor call is the form that can, and a class that
// declares no __init__ reads as taking no arguments.
TEST(PhScriptStubTest, ValuesCanBeConstructedInAWayAcheckerAccepts) {
  const std::string stubs = PhScriptStubGenerator::generatePython();
  EXPECT_TRUE(contains(stubs, "def __init__(self, x: float, y: float) -> None"))
      << "PhVector2f(1.0, 2.0) would not check out";
  // More than one shape is more than one overload.
  EXPECT_TRUE(contains(stubs, "@overload"));
  EXPECT_TRUE(contains(stubs, "from typing import Any, overload"));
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
