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
  const std::string stubs = PhScriptStubGenerator::generatePython();

  const auto dir = std::filesystem::temp_directory_path() / "phantom-stub-test";
  std::filesystem::create_directories(dir);
  const auto path = dir / "PhEngine.pyi";
  {
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    file << stubs;
  }

  // Compiling is the only honest check that the generator emits Python and not
  // just plausible-looking text.
  std::ostringstream command;
  command << "python3 -c \"import py_compile,sys; "
          << "py_compile.compile(sys.argv[1], doraise=True)\" "
          << std::filesystem::path(path).string() << " 2>&1";

  const int status = std::system(command.str().c_str());
  EXPECT_EQ(status, 0) << "generated stubs are not valid Python";

  std::filesystem::remove_all(dir);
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
