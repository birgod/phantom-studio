#include <PhScriptStubGenerator.hpp>
#include <PhTypeInfo.hpp>
#include <PhTypeRegistry.hpp>
#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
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

TEST(PhScriptStubTest, DeclaresABaseBeforeItsSubclass) {
  const std::string stubs = PhScriptStubGenerator::generatePython();

  const size_t base = stubs.find("class PhResource");
  const size_t derived = stubs.find("class PhScriptResource");
  ASSERT_NE(base, std::string::npos);
  ASSERT_NE(derived, std::string::npos);
  // Python evaluates a class statement's bases immediately, so the order in
  // the file is not cosmetic.
  EXPECT_LT(base, derived);
}

TEST(PhScriptStubTest, IsValidPython) {
  const auto root = std::filesystem::temp_directory_path() / "phantom-stub-test";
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

  std::filesystem::remove_all(root);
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
