#pragma once

#include <QString>
#include <QVariantList>
#include <QVariantMap>

class PhCommandServer;
class PhGraphNode;

// What a text with holes (PhTextTemplate) is written from: the outputs there
// are before its node, with what they had in the last run, or have now in a
// graph that goes on. On the graph's thread.
namespace PhGraphHoles {

// What a hole could be: each output, and the members of one that is an object
// or a list. {label: "HTTP Request › json.name", hole: "httpRequest.name" as it
// would be written in `text`, value, port: the output's id, path: ".name"},
// what the node is wired after first.
QVariantList candidates(const PhGraphNode &node, const QString &text);

// `text` filled, and its holes: {filled, holes: [{hole: "order.name", source:
// "HTTP Request › json.name", value, state}], isLive: the values move by
// themselves}. state: "ok"; "missing", what it is wired to has no such member;
// "unwired"; "unknown", nothing has run yet.
QVariantMap describe(const PhGraphNode &node, const QString &text);

// Puts a hole for `path` of the output `portId` in place of the text between
// `start` and `end`, sets the property to it and wires the hole: one step to
// undo. {text, cursor} as it is now; empty when the port is gone.
QVariantMap insert(PhGraphNode &node, PhCommandServer &commands,
                   const QString &property, const QString &text, int start,
                   int end, const QString &portId, const QString &path);

} // namespace PhGraphHoles
