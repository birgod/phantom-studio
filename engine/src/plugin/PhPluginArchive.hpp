#pragma once

#include "reflection/PhApi.hpp"

#include <filesystem>
#include <string>

// A .phplugin is one bundle zipped under its own folder (<Id>/plugin.toml ...),
// as tools/plugin/package.py makes it. Unpacks it into `into`, as <into>/<Id>,
// and returns the id; or nothing, with `error` saying why. Refuses an archive
// that holds anything outside that one folder, a path that climbs out of it,
// or a link: unpacking runs before anything has said the plugin is wanted.
PH_API std::string phUnpackPluginArchive(const std::filesystem::path &archive,
                                         const std::filesystem::path &into,
                                         std::string &error);
