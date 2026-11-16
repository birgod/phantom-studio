#include <reflection/PhApiSnapshot.hpp>
#include <reflection/PhMeta.hpp>
#include <reflection/PhTypeInfo.hpp>
#include <reflection/PhTypeRegistry.hpp>
#include <scene/graph/PhGraphNode.hpp>
#include <scene/graph/PhGraphPort.hpp>
#include <scene/graph/PhGraphScene.hpp>

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include <gtest/gtest.h>

// The engine's API is what reflection shows -- every binding, the MCP tools
// and a plugin's QML reach it through nothing else -- so it is kept as a file
// beside this test (data/PhEngine.api). A change to it is a change a
// script, an agent or a plugin will feel: the diff of that file is what a
// reviewer reads. Run with PH_API_SNAPSHOT_UPDATE=1 to write the new one.
namespace {

namespace fs = std::filesystem;

std::vector<std::string> linesOf(const std::string &text) {
  std::vector<std::string> lines;
  std::istringstream in(text);
  for (std::string line; std::getline(in, line);)
    lines.push_back(line);
  return lines;
}

// The lines only one side has, a few of each, in the order they stand.
std::string difference(const std::string &expected, const std::string &actual) {
  const std::vector<std::string> before = linesOf(expected);
  const std::vector<std::string> after = linesOf(actual);
  const auto missing = [](const std::vector<std::string> &from,
                          const std::vector<std::string> &in, char mark) {
    std::string out;
    int shown = 0;
    for (const std::string &line : from)
      if (std::ranges::find(in, line) == in.end() && shown++ < 20)
        out += std::string(1, mark) + line + "\n";
    return out;
  };
  return missing(before, after, '-') + missing(after, before, '+');
}

// A graph node's pins are API as much as its properties: a connection, a
// script and an agent name them. They exist once a node is made, so they are
// read from one of each kind.
std::string graphPins() {
  PhGraphScene graph;
  PhTypeInfo *base = PhTypeRegistry::getTypeByName("GraphNode");
  std::vector<std::string> kinds;
  for (PhTypeInfo *type : PhTypeRegistry::getAllDerivedTypes(base))
    if (!type->isAbstract() && type->getConstructorCount() > 0 &&
        !type->hasMetadata(PhMeta::EditorOnly))
      kinds.push_back(type->getName());
  std::ranges::sort(kinds);
  std::string out;
  for (const std::string &kind : kinds) {
    PhGraphNode *node = graph.createNode(kind);
    if (!node)
      continue;
    out += "node " + kind + "\n";
    std::vector<std::string> pins;
    for (PhGraphPort *port : node->getAllPorts())
      pins.push_back(std::string("  ") +
                     (port->isInput() ? "input " : "output ") +
                     port->getName() + ": " +
                     (port->isExec() ? std::string("exec") : port->dataType()));
    std::ranges::sort(pins);
    for (const std::string &pin : pins)
      out += pin + "\n";
  }
  return out;
}

TEST(PhApiSnapshot, TheApiIsTheOneCommitted) {
  const std::string actual = phApiSnapshot() + graphPins();
  if (std::getenv("PH_API_SNAPSHOT_UPDATE")) {
    fs::create_directories(fs::path(PH_API_SNAPSHOT_FILE).parent_path());
    std::ofstream(PH_API_SNAPSHOT_FILE, std::ios::binary) << actual;
    GTEST_SKIP() << "wrote " << PH_API_SNAPSHOT_FILE;
  }
  std::ifstream file(PH_API_SNAPSHOT_FILE, std::ios::binary);
  ASSERT_TRUE(file) << PH_API_SNAPSHOT_FILE
                    << " is missing: run with PH_API_SNAPSHOT_UPDATE=1";
  const std::string expected((std::istreambuf_iterator<char>(file)), {});
  EXPECT_TRUE(expected == actual)
      << "The engine's API changed. If that is meant, run this test with "
         "PH_API_SNAPSHOT_UPDATE=1 and commit "
         "engine/test/reflection/data/PhEngine.api with "
         "the change.\n"
      << difference(expected, actual);
}

// Names a script writes and an agent guesses keep one shape: types in
// UpperCamelCase without the Ph prefix, members and parameters in
// lowerCamelCase, a property named for what it is rather than its accessor,
// every type in a signature reflected, and every angle saying its unit.
TEST(PhApiSnapshot, EveryNameKeepsTheRules) {
  std::string found;
  for (const PhApiFinding &finding : phApiLint())
    found += "  " + finding.where + ": " + finding.rule + "\n";
  EXPECT_TRUE(found.empty()) << found;
}

// A pin is named the way a member is, and the exec pins share their words:
// an exec input is an order (trigger, play, stop), an exec output an event
// (done, failed, received). No output takes an input's word -- Manual Trigger
// once fired "trigger", wired into inputs called trigger -- and no output says
// in its own words what every other node already says.
TEST(PhApiSnapshot, PinsKeepOneVocabulary) {
  const std::map<std::string, std::string> synonyms = {
      {"finished", "done"}, {"completed", "done"}, {"complete", "done"},
      {"error", "failed"},  {"fail", "failed"},    {"failure", "failed"},
  };
  std::set<std::string> orders, events;
  std::string found;
  std::string node;
  std::istringstream in(graphPins());
  for (std::string line; std::getline(in, line);) {
    if (line.starts_with("node ")) {
      node = line.substr(5);
      continue;
    }
    std::istringstream words(line);
    std::string direction, name, type;
    words >> direction >> name >> type;
    name.pop_back(); // the colon
    // A Switch's case pins are the values they match (0, 1, ...).
    const bool caseValue =
        !name.empty() && std::ranges::all_of(name, [](unsigned char c) {
          return std::isdigit(c);
        });
    if (!caseValue &&
        (name.empty() || !std::islower(static_cast<unsigned char>(name[0])) ||
         !std::ranges::all_of(name,
                              [](unsigned char c) { return std::isalnum(c); })))
      found += "  " + node + "." + name + ": named in lowerCamelCase\n";
    if (type != "exec")
      continue;
    (direction == "input" ? orders : events).insert(name);
    if (direction == "output")
      if (auto it = synonyms.find(name); it != synonyms.end())
        found += "  " + node + "." + name + ": say " + it->second + "\n";
  }
  for (const std::string &event : events)
    if (orders.count(event))
      found += "  exec output '" + event + "' is also an exec input's name\n";
  EXPECT_TRUE(found.empty()) << found;
}

// What the API says about itself is what the generated documentation, the
// property panel's tooltips and an agent's describe calls show. These floors
// only rise: a member added without a description lowers the share and fails
// here, and a raised share is written in.
TEST(PhApiSnapshot, TheShareThatIsDescribedDoesNotFall) {
  const PhApiCoverage c = phApiCoverage();
  const auto share = [](int part, int whole) {
    return whole ? 100.0 * part / whole : 100.0;
  };
  EXPECT_GE(share(c.typesDescribed, c.types), 6.8)
      << c.typesDescribed << " of " << c.types << " types";
  EXPECT_GE(share(c.propertiesDescribed, c.properties), 29.4)
      << c.propertiesDescribed << " of " << c.properties << " properties";
  EXPECT_GE(share(c.methodsDescribed, c.methods), 11.4)
      << c.methodsDescribed << " of " << c.methods << " methods";
}

} // namespace
