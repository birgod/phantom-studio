#include <PhEngine.hpp>
#include <os/PhFilePath.hpp>
#include <scripting/PhScriptingServer.hpp>

#include <filesystem>
#include <fstream>
#include <string>

#include <gtest/gtest.h>

// Apart from PhantomPythonTest: the setting is read once, as the plugin
// starts, so a run with it set is an engine of its own.
namespace {

namespace fs = std::filesystem;

void write(const fs::path &file, const std::string &text) {
  fs::create_directories(file.parent_path());
  std::ofstream(file) << text;
}

} // namespace

// A virtual environment named in PythonSettings: what is installed in it
// imports, .pth files included, in the Python the plugin carries.
TEST(PhPythonInstallation, AVirtualEnvironmentsPackagesImport) {
  const fs::path venv = PhFilePath::userRoot() / "venv";
  write(venv / "pyvenv.cfg", "home = C:\\Python\nversion = " PH_PYTHON_VERSION
                             ".0\ninclude-system-site-packages = false\n");
  const fs::path packages =
#ifdef _WIN32
      venv / "Lib" / "site-packages";
#else
      venv / "lib" / "python" PH_PYTHON_VERSION / "site-packages";
#endif
  write(packages / "phantom_venv_probe.py", "answer = 42\n");
  write(venv / "elsewhere" / "phantom_pth_probe.py", "answer = 7\n");
  write(packages / "elsewhere.pth",
        PhFilePath::toUtf8(venv / "elsewhere") + "\n");
  write(PhFilePath::userRoot() / "settings.toml",
        "[PythonSettings]\ninstallation = '" + PhFilePath::toUtf8(venv) +
            "'\n");

  auto &engine = PhEngine::getInstance();
  ASSERT_TRUE(engine.initialize());
  auto *scripting = engine.findSubsystem<PhScriptingServer>();
  ASSERT_NE(scripting, nullptr);
  ASSERT_TRUE(scripting->hasLanguage("python"))
      << "the plugin did not start with the environment set";

  const PhScriptResult result = scripting->runString(
      "import phantom_venv_probe, phantom_pth_probe\n"
      "phantom_venv_probe.answer + phantom_pth_probe.answer",
      "python");
  EXPECT_TRUE(result.success) << result.diagnostic;
  EXPECT_EQ(result.value.toInteger(), 49);
  engine.finalize();
}

// Catches an engine module listed in PyImport_Inittab: Py_Finalize keeps the
// entry, and once the plugin is unmapped the next start reads its freed name
// and crashes -- only where the plugin really leaves memory (an LTO build), so
// the entry itself is what is checked.
TEST(PhPythonInstallation, TheEngineModuleComesBackWhenTheEngineStartsAgain) {
  auto &engine = PhEngine::getInstance();
  for (int start = 0; start < 2; ++start) {
    ASSERT_TRUE(engine.initialize()) << "start " << start;
    auto *scripting = engine.findSubsystem<PhScriptingServer>();
    ASSERT_NE(scripting, nullptr);
    ASSERT_TRUE(scripting->hasLanguage("python"));

    const PhScriptResult result =
        scripting->runString("import sys, PhantomEngine\n"
                             "f\"{'PhantomEngine' in sys.builtin_module_names} "
                             "{PhantomEngine.__name__}\"",
                             "python");
    EXPECT_TRUE(result.success)
        << "start " << start << ": " << result.diagnostic;
    EXPECT_EQ(result.value.toString(), "False PhantomEngine")
        << "start " << start;
    engine.finalize();
  }
}
