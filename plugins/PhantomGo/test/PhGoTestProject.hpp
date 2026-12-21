#pragma once

#include <PhEngine.hpp>
#include <scripting/PhScriptDomain.hpp>
#include <scripting/PhScriptInstance.hpp>
#include <scripting/PhScriptingServer.hpp>

#include <filesystem>
#include <fstream>
#include <memory>
#include <random>
#include <string>

#include <gtest/gtest.h>

// An engine with a project of its own open. ⚠️ Every test in a process of its
// own, as ctest runs them: a Go library is never unloaded.
class PhGoTestProject : public ::testing::Test {
protected:
  void SetUp() override {
    // Resolved: a path the compiler gives back is (macOS keeps /tmp elsewhere).
    folder = std::filesystem::weakly_canonical(
                 std::filesystem::temp_directory_path()) /
             "PhantomGoTest" / std::to_string(std::random_device{}());
    std::filesystem::create_directories(folder / "assets");
    std::ofstream(folder / "phantom.toml")
        << "[paths]\nassets = 'assets'\n\n[phantom]\nname = 'PhantomGoTest'\n";
    ASSERT_TRUE(PhEngine::instance().initialize());
    ASSERT_NE(PhEngine::instance().openProject(folder.string()), nullptr);
    scripting = PhEngine::instance().findSubsystem<PhScriptingServer>();
    ASSERT_NE(scripting, nullptr);
    ASSERT_TRUE(scripting->hasLanguage("go"));
    domain = scripting->domain("go");
    ASSERT_NE(domain, nullptr);
  }

  void TearDown() override {
    domain.reset();
    PhEngine::instance().finalize();
    std::error_code ec; // Windows keeps the libraries that are loaded
    std::filesystem::remove_all(folder, ec);
  }

  // Writes assets/<name>.go and builds with it.
  PhScriptModuleResult load(const std::string &name, const std::string &code) {
    PhScriptModuleSource source;
    source.id = name;
    source.path = (folder / "assets" / (name + ".go")).string();
    source.code = code;
    std::filesystem::create_directories(
        std::filesystem::path(source.path).parent_path());
    std::ofstream(source.path, std::ios::binary) << code;
    return domain->loadModule(source);
  }

  std::filesystem::path folder;
  PhScriptingServer *scripting = nullptr;
  std::shared_ptr<PhScriptDomain> domain;
};
