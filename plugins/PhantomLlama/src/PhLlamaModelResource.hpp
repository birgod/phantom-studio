#pragma once

#include <resource/ai/PhAiModelResource.hpp>

// A GGUF model for llama.cpp, imported into the project (or referenced where
// it lies). An LLM node, an agent or a knowledge base names it by its id.
class PhLlamaModelResource : public PhAiModelResource {};
