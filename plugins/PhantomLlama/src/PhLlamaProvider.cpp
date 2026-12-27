#include "PhLlamaProvider.hpp"

#include <ai/PhAiTypes.hpp>
#include <core/PhLog.hpp>
#include <os/PhEnvironment.hpp>
#include <resource/ai/PhAiModelResource.hpp>
#include <settings/PhSettingsServer.hpp>
#include "PhLlamaSettings.hpp"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <mutex>
#include <string>
#include <vector>

#include <chat.h>
#include <common.h>
#include <llama.h>

namespace {

std::once_flag g_backendOnce;
void ensureBackend() {
  std::call_once(g_backendOnce, [] { llama_backend_init(); });
}

// Positions continue from the context's memory; only the last token's logits
// come out (an embedding context outputs every token regardless).
int32_t decode(llama_context *ctx, const llama_token *tokens, int32_t count) {
  common_batch batch = common_batch_get_one(ctx, tokens, count);
  return llama_process(ctx, LLAMA_PROCESS_TYPE_DECODE, batch.get());
}

// One piece of text into tokens. Special tokens are read only in the
// template's own text: in what the user wrote they are plain text.
bool appendTokens(const llama_vocab *vocab, const std::string &text,
                  bool addSpecial, bool parseSpecial,
                  std::vector<llama_token> &tokens) {
  const int32_t needed =
      -llama_tokenize(vocab, text.c_str(), (int32_t)text.size(), nullptr, 0,
                      addSpecial, parseSpecial);
  if (needed < 0)
    return false;
  const size_t at = tokens.size();
  tokens.resize(at + needed);
  return llama_tokenize(vocab, text.c_str(), (int32_t)text.size(),
                        tokens.data() + at, needed, addSpecial,
                        parseSpecial) == needed;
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

// What Default is: this machine's setting, then the environment (which is
// what CI supplies), then the project's own (its first GGUF asset).
std::string fallbackModel() {
  if (const auto *settings = PhSettingsServer::section<PhLlamaSettings>();
      settings && !settings->modelPath.empty())
    return settings->modelPath;
  if (auto env = PhEnvironment::get("PHANTOM_LLAMA_MODEL"))
    return std::move(*env);
  const auto assets = phAiModelAssets("LlamaModelResource");
  return assets.empty() ? std::string() : assets.front();
}

// A model asset's file, a path, or -- for anything else (empty, or a model
// another provider runs) -- the default's.
std::string resolveModelPath(const std::string &requestModel) {
  std::error_code ec;
  if (const std::string file = phAiModelFile(requestModel);
      !file.empty() && std::filesystem::is_regular_file(file, ec))
    return file;
  return phAiModelFile(fallbackModel());
}

// PhAiMessage[] -> common_chat_msg[], carrying assistant tool calls and tool
// results so the model sees the full ReAct history.
std::vector<common_chat_msg>
toChatMessages(const std::vector<PhAiMessage> &messages) {
  std::vector<common_chat_msg> out;
  out.reserve(messages.size());
  for (const auto &m : messages) {
    common_chat_msg cm;
    cm.role = roleName(m.role);
    cm.content = m.content;
    if (m.role == PhAiRole::Assistant) {
      for (const auto &tc : m.toolCalls.elements()) {
        common_chat_tool_call c;
        c.name = tc.value("name", std::string());
        c.id = tc.value("id", std::string());
        const PhArchive args = tc.value("arguments", PhArchive::object());
        c.arguments = args.isString() ? args.asString() : args.toJson();
        cm.tool_calls.push_back(std::move(c));
      }
    }
    if (m.role == PhAiRole::Tool)
      cm.tool_call_id = m.toolCallId;
    out.push_back(std::move(cm));
  }
  return out;
}

std::vector<common_chat_tool>
toChatTools(const std::vector<PhAiToolSpec> &tools) {
  std::vector<common_chat_tool> out;
  out.reserve(tools.size());
  for (const auto &t : tools) {
    common_chat_tool ct;
    ct.name = t.name;
    ct.description = t.description;
    ct.parameters = t.inputSchema.isNull() ? "{}" : t.inputSchema.toJson();
    out.push_back(std::move(ct));
  }
  return out;
}

} // namespace

struct PhLlamaProvider::Impl {
  std::mutex mutex;
  std::string loadedPath;
  llama_model *model = nullptr;
  llama_context *ctx = nullptr;
  llama_context *embCtx = nullptr; // separate context in embedding mode
  const llama_vocab *vocab = nullptr;
  common_chat_templates_ptr tmpls;

  ~Impl() {
    if (embCtx)
      llama_free(embCtx);
    if (ctx)
      llama_free(ctx);
    if (model)
      llama_model_free(model);
  }

  bool ensureLoaded(const std::string &path) {
    if (model && path == loadedPath)
      return true;
    if (embCtx) {
      llama_free(embCtx);
      embCtx = nullptr;
    }
    if (ctx) {
      llama_free(ctx);
      ctx = nullptr;
    }
    if (model) {
      llama_model_free(model);
      model = nullptr;
    }
    tmpls.reset();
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
    try {
      tmpls = common_chat_templates_init(model, "");
    } catch (const std::exception &e) {
      PH_LOG_WARN("Llama: chat template init failed ({}), using fallback",
                  e.what());
      tmpls.reset();
    }
    loadedPath = path;
    return true;
  }

  // Lazily create a second context in embedding mode (mean pooling), sharing
  // the loaded model.
  bool ensureEmbedContext() {
    if (embCtx)
      return true;
    llama_context_params ep = llama_context_default_params();
    ep.embeddings = true;
    ep.pooling_type = LLAMA_POOLING_TYPE_MEAN;
    ep.n_ctx = 4096;
    embCtx = llama_init_from_model(model, ep);
    if (!embCtx)
      PH_LOG_ERROR("Llama: failed to create embedding context");
    return embCtx != nullptr;
  }

  // Build the prompt (and pick a parse format) from the request, using the
  // model's chat template with tool support. Falls back to a plain role: format
  // when the template is unavailable.
  common_chat_params buildPrompt(const PhAiRequest &request) {
    common_chat_params params;
    if (tmpls) {
      common_chat_templates_inputs inputs;
      inputs.messages = toChatMessages(request.messages);
      inputs.tools = toChatTools(request.tools);
      inputs.use_jinja = true;
      inputs.add_generation_prompt = true;
      // A reply of a schema's shape is held to it by a grammar from the first
      // token, which leaves no room to think first.
      if (request.schema.isObject() && request.tools.empty()) {
        inputs.json_schema = request.schema.toJson();
        inputs.enable_thinking = false;
      }
      try {
        return common_chat_templates_apply(tmpls.get(), inputs);
      } catch (const std::exception &e) {
        PH_LOG_WARN("Llama: template apply failed ({}), using fallback",
                    e.what());
      }
    }
    std::string prompt;
    for (const auto &m : request.messages)
      prompt += std::string(roleName(m.role)) + ": " + m.content + "\n";
    prompt += "assistant:";
    params.prompt = common_chat_prompt(std::move(prompt));
    params.format = COMMON_CHAT_FORMAT_CONTENT_ONLY;
    return params;
  }
};

PhLlamaProvider::PhLlamaProvider() : _impl(std::make_unique<Impl>()) {}
PhLlamaProvider::~PhLlamaProvider() = default;

std::string PhLlamaProvider::defaultModel() const { return fallbackModel(); }

std::vector<std::string> PhLlamaProvider::modelNames(std::stop_token) const {
  std::vector<std::string> models;
  if (std::string fallback = fallbackModel(); !fallback.empty())
    models.push_back(std::move(fallback));
  for (auto &id : phAiModelAssets("LlamaModelResource"))
    if (std::find(models.begin(), models.end(), id) == models.end())
      models.push_back(std::move(id));
  return models;
}

PhAiResponse PhLlamaProvider::complete(const PhAiRequest &request) {
  return complete(request, {});
}

PhAiResponse PhLlamaProvider::complete(const PhAiRequest &request,
                                       const TokenCallback &onToken) {
  PhAiResponse response;
  ensureBackend();

  const std::string path = resolveModelPath(request.model);
  if (path.empty()) {
    response.errorMessage =
        "No GGUF model: import one into the project, or set one in "
        "Settings > AI > Llama";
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

  const common_chat_params params = _impl->buildPrompt(request);
  std::vector<llama_token> tokens;
  for (size_t i = 0; i < params.prompt.parts.size(); ++i) {
    const auto &part = params.prompt.parts[i];
    if (!appendTokens(vocab, part.text, /*addSpecial=*/i == 0,
                      /*parseSpecial=*/!part.is_input(), tokens)) {
      response.errorMessage = "Tokenization failed";
      return response;
    }
  }
  if (tokens.empty()) {
    response.errorMessage = "Tokenization failed";
    return response;
  }
  response.promptTokens = (int)tokens.size();

  // Decode the prompt in n_batch-sized chunks.
  const int32_t nBatch = (int32_t)llama_n_batch(ctx);
  for (size_t off = 0; off < tokens.size(); off += nBatch) {
    const int32_t count =
        (int32_t)std::min<size_t>(nBatch, tokens.size() - off);
    if (decode(ctx, tokens.data() + off, count) != 0) {
      response.errorMessage = "llama_process failed on prompt";
      return response;
    }
  }

  // Sampler chain: greedy for temperature<=0, else temperature + distribution.
  llama_sampler *smpl =
      llama_sampler_chain_init(llama_sampler_chain_default_params());
  if (request.schema.isObject() && !params.grammar.empty() &&
      !params.grammar_lazy) {
    llama_sampler *grammar =
        llama_sampler_init_grammar(vocab, params.grammar.c_str(), "root");
    if (!grammar) {
      llama_sampler_free(smpl);
      response.errorMessage = "the schema could not be made a grammar";
      return response;
    }
    llama_sampler_chain_add(smpl, grammar);
  }
  if (request.temperature <= 0.0f) {
    llama_sampler_chain_add(smpl, llama_sampler_init_greedy());
  } else {
    llama_sampler_chain_add(smpl, llama_sampler_init_temp(request.temperature));
    llama_sampler_chain_add(smpl, llama_sampler_init_dist(LLAMA_DEFAULT_SEED));
  }

  const int maxTokens = request.maxTokens > 0 ? request.maxTokens : 512;
  std::string text;
  // What the parser reads: the same output with its tokens, special ones
  // spelled out (tool-call markers often are special tokens).
  common_chat_input output;
  int generated = 0;
  bool stopped = false;
  for (; generated < maxTokens && !stopped; ++generated) {
    llama_token id = llama_sampler_sample(smpl, ctx, -1);
    if (llama_vocab_is_eog(vocab, id))
      break;

    char piece[256];
    int32_t pn =
        llama_token_to_piece(vocab, id, piece, sizeof(piece), 0, false);
    if (pn > 0) {
      text.append(piece, pn);
      if (onToken)
        onToken(std::string(piece, pn));
    }
    char spelled[256];
    const int32_t sn =
        llama_token_to_piece(vocab, id, spelled, sizeof(spelled), 0, true);
    output.append(sn > 0 ? std::string(spelled, sn) : std::string(), id);

    // Stop at any template-provided stop string.
    for (const auto &stop : params.additional_stops) {
      const size_t at = text.find(stop);
      if (at != std::string::npos) {
        text.erase(at);
        if (const size_t cut = output.text.find(stop); cut != std::string::npos)
          output.truncate(cut);
        stopped = true;
        break;
      }
    }

    if (decode(ctx, &id, 1) != 0)
      break;
  }
  llama_sampler_free(smpl);

  // Parse the model output into text + structured tool calls.
  response.ok = true;
  response.completionTokens = generated;
  response.message.role = PhAiRole::Assistant;
  try {
    // The format comes over by conversion; the template's parser and the
    // tokens of the generation prompt do not.
    common_chat_parser_params syntax(params);
    syntax.generation_prompt =
        common_chat_input_tokenize(vocab, params.generation_prompt);
    syntax.parser = params.parser;
    common_chat_msg parsed =
        common_chat_parse(output, /*is_partial=*/false, syntax);

    if (!parsed.tool_calls.empty()) {
      response.message.content = parsed.content;
      PhArchive calls = PhArchive::array();
      int i = 0;
      for (const auto &tc : parsed.tool_calls) {
        bool ok = false;
        PhArchive args = PhArchive::fromJson(tc.arguments, &ok);
        if (!ok)
          args = tc.arguments;
        calls.push(PhArchive::object(
            {{"id", tc.id.empty() ? "call_" + std::to_string(i) : tc.id},
             {"name", tc.name},
             {"arguments", std::move(args)}}));
        ++i;
      }
      response.message.toolCalls = std::move(calls);
    } else {
      response.message.content = parsed.content.empty() ? text : parsed.content;
    }
  } catch (const std::exception &e) {
    PH_LOG_WARN("Llama: output parse failed ({}), returning raw text",
                e.what());
    response.message.content = text;
  }
  return response;
}

std::vector<float> PhLlamaProvider::embed(const std::string &text) {
  ensureBackend();
  const std::string path = resolveModelPath({});
  if (path.empty())
    return {};

  std::lock_guard<std::mutex> lock(_impl->mutex);
  if (!_impl->ensureLoaded(path) || !_impl->ensureEmbedContext())
    return {};

  llama_context *ctx = _impl->embCtx;
  const llama_vocab *vocab = _impl->vocab;

  int32_t needed = -llama_tokenize(vocab, text.c_str(), (int32_t)text.size(),
                                   nullptr, 0, /*add_special=*/true,
                                   /*parse_special=*/true);
  if (needed <= 0)
    return {};
  std::vector<llama_token> tokens(needed);
  llama_tokenize(vocab, text.c_str(), (int32_t)text.size(), tokens.data(),
                 (int32_t)tokens.size(), true, true);

  llama_memory_clear(llama_get_memory(ctx), true);
  if (decode(ctx, tokens.data(), (int32_t)tokens.size()) != 0) {
    PH_LOG_ERROR("Llama: embedding decode failed");
    return {};
  }

  const int nEmbd = llama_model_n_embd(_impl->model);
  const float *emb = llama_get_embeddings_seq(ctx, 0);
  if (!emb || nEmbd <= 0)
    return {};

  std::vector<float> out(emb, emb + nEmbd);
  double norm = 0.0;
  for (float v : out)
    norm += static_cast<double>(v) * v;
  norm = std::sqrt(norm);
  if (norm > 0.0)
    for (float &v : out)
      v = static_cast<float>(v / norm);
  return out;
}
