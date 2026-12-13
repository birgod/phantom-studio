#pragma once

#include <filesystem>
#include <string_view>

// A file of the running test's own (PhTestDirectories.cpp), its folder made:
// gone after the test, never shared with one running beside it.
std::filesystem::path phTestFile(std::string_view name);
