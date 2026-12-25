#include "graph/run/PhGraphParts.hpp"

#include "graph/run/PhGraphLibrary.hpp"
#include "serialization/PhIdRemap.hpp"

#include <algorithm>
#include <optional>
#include <utility>

namespace {

struct Inliner {
  PhGraphLibrary &library;
  PhInlinedGraph &graph;
  // The graphs what is being written is in.
  std::vector<std::string> around;

  // `within`: the outermost Graph node the container is in, if any.
  void visit(PhArchive &container,
             const std::optional<PhInlinedGraph::Origin> &within) {
    if (const PhArchive *nodes = container.find("nodes");
        !nodes || !nodes->isArray())
      return;
    for (PhArchive &node : container["nodes"].elements()) {
      if (within)
        graph.origins[node.value("id", "")] = *within;
      if (node.value("__type", "") == "GraphPartNode")
        inlinePart(node, within);
      else
        visit(node, within);
    }
  }

  void inlinePart(PhArchive &node,
                  const std::optional<PhInlinedGraph::Origin> &within) {
    const std::string id = node.value("id", "");
    const std::string name = node.value("name", "");
    const std::string part = node.value("graph", "");
    node["__type"] = PhArchive("GroupNode");
    node.remove("graph");
    node.remove("mode");
    node["nodes"] = PhArchive::array();
    node["connections"] = PhArchive::array();
    if (part.empty())
      return;
    if (std::ranges::find(graph.parts, part) == graph.parts.end())
      graph.parts.push_back(part);
    const auto definition = library.latest(part);
    if (!definition->error.empty() || definition->family.empty() ||
        std::ranges::find(around, definition->assetId) != around.end())
      return;
    PhArchive contents = definition->archive;
    PhIdRemap::derive(contents, id);
    for (const char *list : {"nodes", "connections"})
      if (contents.find(list))
        node[list] = std::move(contents[list]);
    around.push_back(definition->assetId);
    visit(node, within ? PhInlinedGraph::Origin{within->node,
                                                within->where + " › " + name}
                       : PhInlinedGraph::Origin{id, name});
    around.pop_back();
  }
};

} // namespace

PhInlinedGraph phInlineParts(PhArchive model, PhGraphLibrary &library) {
  PhInlinedGraph graph;
  Inliner{library, graph, {}}.visit(model, std::nullopt);
  graph.model = std::move(model);
  return graph;
}
