#include "PhLlamaProvider.hpp"
#include <PhAiTypes.hpp>
#include <PhLog.hpp>
#include <cstdlib>
#include <filesystem>
#include <llama.h>
#include <mutex>
#include <string>
#include <vector>

namespace {

std::once_flag g_backendOnce;
void ensureBackend() {
  std::call_once(g_backendOnce, [] { llama_backend_init(); });
}

const char *roleName(PhAiRole role) {
  switch (role) {
  case PhAiRole::System:
    return "system";
  case PhAiRole::Assistant:
    return "assistant";
  case PhAiRole::Tool:
    return "tool";
  default:
    return "user";
  }
}

// Resolve the GGUF path: request model if it is an existing file, else the
// PHANTOM_LLAMA_MODEL environment variable.
std::string resolveModelPath(const std::string &requestModel) {
  if (!requestModel.empty() && std::filesystem::exists(requestModel))
    return requestModel;
  if (const char *env = std::getenv("PHANTOM_LLAMA_MODEL"))
    return env;
  return {};
}

std::string buildPrompt(llama_model *model,
                        const std::vector<PhAiMessage> &messages) {
  std::vector<std::string> roles, contents;
  roles.reserve(messages.size());
  contents.reserve(messages.size());
  std::vector<llama_chat_message> chat;
  chat.reserve(messages.size());
  size_t approx = 0;
  for (const auto &m : messages) {
    roles.emplace_back(roleName(m.role));
    contents.emplace_back(m.content);
    chat.push_back({roles.back().c_str(), contents.back().c_str()});
    approx += m.content.size() + 32;
  }

  const char *tmpl = llama_model_chat_template(model, nullptr);
  if (tmpl) {
    std::vector<char> buf(approx + 256);
    int32_t n = llama_chat_apply_template(tmpl, chat.data(), chat.size(), true,
                                          buf.data(), (int32_t)buf.size());
    if (n > (int32_t)buf.size()) {
      buf.resize(n);
      n = llama_chat_apply_template(tmpl, chat.data(), chat.size(), true,
                                    buf.data(), (int32_t)buf.size());
    }
    if (n > 0)
      return std::string(buf.data(), n);
  }

  // Fallback for models without an embedded template.
  std::string prompt;
  for (const auto &m : messages)
    prompt += std::string(roleName(m.role)) + ": " + m.content + "\n";
  prompt += "assistant:";
  return prompt;
}

} // namespace

struct PhLlamaProvider::Impl {
  std::mutex mutex;
  std::string loadedPath;
  llama_model *model = nullptr;
  llama_context *ctx = nullptr;
  const llama_vocab *vocab = nullptr;

  ~Impl() {
    if (ctx)
      llama_free(ctx);
    if (model)
      llama_model_free(model);
  }

  bool ensureLoaded(const std::string &path) {
    if (model && path == loadedPath)
      return true;
    if (ctx) {
      llama_free(ctx);
      ctx = nullptr;
    }
    if (model) {
      llama_model_free(model);
      model = nullptr;
    }
    loadedPath.clear();

    llama_model_params mparams = llama_model_default_params();
    model = llama_model_load_from_file(path.c_str(), mparams);
    if (!model) {
      PH_LOG_ERROR("Llama: failed to load model {}", path);
      return false;
    }
    vocab = llama_model_get_vocab(model);

    llama_context_params cparams = llama_context_default_params();
    cparams.n_ctx = 4096;
    ctx = llama_init_from_model(model, cparams);
    if (!ctx) {
      PH_LOG_ERROR("Llama: failed to create context for {}", path);
      llama_model_free(model);
      model = nullptr;
      return false;
    }
    loadedPath = path;
    return true;
  }
};

PhLlamaProvider::PhLlamaProvider() : _impl(std::make_unique<Impl>()) {}
PhLlamaProvider::~PhLlamaProvider() = default;

std::string PhLlamaProvider::defaultModel() const {
  if (const char *env = std::getenv("PHANTOM_LLAMA_MODEL"))
    return env;
  return {};
}

std::vector<std::string> PhLlamaProvider::modelNames() const {
  const std::string m = defaultModel();
  return m.empty() ? std::vector<std::string>{} : std::vector<std::string>{m};
}

PhAiResponse PhLlamaProvider::complete(const PhAiRequest &request) {
  PhAiResponse response;
  ensureBackend();

  const std::string path = resolveModelPath(request.model);
  if (path.empty()) {
    response.errorMessage =
        "No GGUF model (set PHANTOM_LLAMA_MODEL or request.model)";
    return response;
  }

  std::lock_guard<std::mutex> lock(_impl->mutex);
  if (!_impl->ensureLoaded(path)) {
    response.errorMessage = "Failed to load model: " + path;
    return response;
  }

  llama_context *ctx = _impl->ctx;
  const llama_vocab *vocab = _impl->vocab;

  // Fresh conversation each call: the request carries the full history.
  llama_memory_clear(llama_get_memory(ctx), true);

  const std::string prompt = buildPrompt(_impl->model, request.messages);

  // Tokenize (size probe, then fill).
  int32_t needed = -llama_tokenize(vocab, prompt.c_str(), (int32_t)prompt.size(),
                                   nullptr, 0, /*add_special=*/true,
                                   /*parse_special=*/true);
  if (needed <= 0) {
    response.errorMessage = "Tokenization failed";
    return response;
  }
  std::vector<llama_token> tokens(needed);
  llama_tokenize(vocab, prompt.c_str(), (int32_t)prompt.size(), tokens.data(),
                 (int32_t)tokens.size(), true, true);
  response.promptTokens = (int)tokens.size();

  // Decode the prompt in n_batch-sized chunks (positions auto-tracked).
  const int32_t nBatch = (int32_t)llama_n_batch(ctx);
  for (size_t off = 0; off < tokens.size(); off += nBatch) {
    const int32_t count =
        (int32_t)std::min<size_t>(nBatch, tokens.size() - off);
    llama_batch batch = llama_batch_get_one(tokens.data() + off, count);
    if (llama_decode(ctx, batch) != 0) {
      response.errorMessage = "llama_decode failed on prompt";
      return response;
    }
  }

  // Sampler chain: greedy for temperature<=0, else temperature + distribution.
  llama_sampler *smpl =
      llama_sampler_chain_init(llama_sampler_chain_default_params());
  if (request.temperature <= 0.0f) {
    llama_sampler_chain_add(smpl, llama_sampler_init_greedy());
  } else {
    llama_sampler_chain_add(smpl, llama_sampler_init_temp(request.temperature));
    llama_sampler_chain_add(smpl, llama_sampler_init_dist(LLAMA_DEFAULT_SEED));
  }

  const int maxTokens = request.maxTokens > 0 ? request.maxTokens : 512;
  std::string text;
  int generated = 0;
  for (; generated < maxTokens; ++generated) {
    llama_token id = llama_sampler_sample(smpl, ctx, -1);
    if (llama_vocab_is_eog(vocab, id))
      break;

    char piece[256];
    int32_t pn = llama_token_to_piece(vocab, id, piece, sizeof(piece), 0, false);
    if (pn > 0)
      text.append(piece, pn);

    llama_batch batch = llama_batch_get_one(&id, 1);
    if (llama_decode(ctx, batch) != 0)
      break;
  }
  llama_sampler_free(smpl);

  response.ok = true;
  response.completionTokens = generated;
  response.message.role = PhAiRole::Assistant;
  response.message.content = std::move(text);
  return response;
}
