#pragma once

#include "PhApi.hpp"
#include <string>

class PhAiServer;
class PhAiProvider;

// Shared helpers for embedding consumers (graph nodes, knowledge base wiring).
namespace PhAiEmbedding {

// Resolve an embedding-capable provider. When name is given, return that
// provider only if it supports embedding. When name is empty, prefer the
// default provider if it embeds, otherwise the first registered provider that
// does. Returns null when none qualifies.
PH_API PhAiProvider *resolveEmbeddingProvider(PhAiServer &server,
                                              const std::string &name);

} // namespace PhAiEmbedding
