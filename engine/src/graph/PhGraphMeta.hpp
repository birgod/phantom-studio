#pragma once

#include "reflection/PhMetaKey.hpp"

// Metadata of graph nodes.
namespace PhMeta {
// Property-level, on a node's text: it may have holes, "{{order.name}}", each
// name an input pin of the node (PhTextTemplate, PhGraphNode::syncHoles).
inline constexpr PhMetaFlag TextTemplate{"textTemplate"};
// Type-level, on a node kind that runs for as long as its graph does -- a
// clock, a listener, a place in the audio chain. A OneShot Graph Scene's runs
// end, so they hold none.
inline constexpr PhMetaFlag LiveOnly{"liveOnly"};
// Type-level, on a node kind whose events start runs of a OneShot graph (a
// webhook, a schedule): it listens in the open graph and, in a run's instance,
// gives the event that run is for. LiveOnly does not keep it out of one, but
// out of a For Each.
inline constexpr PhMetaFlag StartsRuns{"startsRuns"};
// Type-level, on the type a family of node kinds derives from: the graphs its
// nodes are for (PhGraph::family), which offer these and no others. Several
// are separated by spaces; a node kind that says its own is for those alone.
// Without it a node is for a graph that plays; "*" is for any graph. Asked by
// PhGraph::takesNode.
inline constexpr PhMetaKey<std::string> GraphFamily{"graphFamily"};
// Type-level, on a node kind that says what a whole graph comes to: it has no
// place in a graph that is a part of others (PhShaderFunctionResource).
inline constexpr PhMetaFlag WholeGraph{"wholeGraph"};
} // namespace PhMeta
