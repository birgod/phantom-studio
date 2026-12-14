#pragma once

#include <filesystem>
#include <string>
#include <vector>

// The packages a project's scripts import, installed with pip into
// <project>/.phantom/python/<platform> and put on sys.path. The folder ships
// with an export, so the exported program finds them installed and never runs
// pip.
//
// pip runs on a thread of its own: a first install downloads, and opening a
// project must not wait for it. An install already done is put on sys.path at
// once, so scripts that start with the project can import it.
class PhPythonPackages {
public:
  // `python` is the interpreter that runs pip; empty installs nothing.
  static void start(std::filesystem::path python);
  // Ends an install under way. Before the interpreter goes.
  static void stop();
  // Makes the folder match the project's settings. Main thread.
  static void sync();

  // Where a project's packages go on this platform.
  static std::filesystem::path folderOf(const std::filesystem::path &project);
  // What a folder installed for `requirements` records, so an unchanged list
  // installs nothing.
  static std::string stampOf(const std::vector<std::string> &requirements);
};
