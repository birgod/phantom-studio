#pragma once

#include "ai/PhAiTypes.hpp"
#include "core/PhProvider.hpp"
#include "reflection/PhApi.hpp"

#include <functional>
#include <memory>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

class PhAgentBackend;
class PhAiSignIn;
class PhHttpClient;
class PhMcpServer;

// What a provider sets on the client it asks a service's HTTP API with: a
// busy or overloaded answer (429, 529, 5xx) or none is asked again, a few
// times, as Retry-After says; and `stop` ends the request.
PH_API void phAiHttpDefaults(PhHttpClient &client, std::stop_token stop = {});

// What a node or panel needs from a provider, to find or offer only those that
// can.
enum class PhAiNeed { Chat, Tools, Vision, Embedding };

// What an agent a provider creates is wired to.
struct PhAgentEnvironment {
  PhMcpServer *mcp = nullptr; // where the engine's tools are; may be null
  std::string workingDirectory;
  int maxIterations = 8; // tool rounds per turn, for loops the engine runs
  // Pictures a conversation the engine keeps holds on to, the latest ones;
  // 0 = all. A CLI keeps its own conversation and is not told.
  int keptImages = 0;
};

// An AI service, implemented by plugins and registered with PhAiServer under
// its name: what the agent panel lists, and what a plugin's model node asks.
// Nothing runs a provider directly: it is run as a PhChatModel (phChatModel)
// or a PhEmbedder (phEmbedder), with the model and settings it is asked with.
// complete() is blocking. A provider that is itself an agent (a CLI with its
// own tool loop) says so by creating its own backend.
class PH_API PhAiProvider : public PhProvider {
public:
  static constexpr std::string_view kKind = "ai";
  virtual ~PhAiProvider() = default;

  virtual std::string displayName() const { return name(); }

  // Capability hints for model/feature selection. A provider that only
  // embeds says it does not chat, and is then never anyone's default for
  // conversation. (Speech is not a provider's: voice, transcriber and voice
  // detector nodes bring it.)
  virtual bool supportsChat() const { return true; }
  virtual bool supportsTools() const { return false; }
  virtual bool supportsVision() const { return false; }
  // Reads attached files (a PDF) as documents, not as pictures of pages.
  virtual bool supportsDocuments() const { return false; }
  virtual bool supportsStreaming() const { return false; }
  // Holds its reply to PhAiRequest::schema itself (structured output).
  virtual bool supportsSchema() const { return false; }
  virtual bool supportsEmbedding() const { return false; }
  bool can(PhAiNeed need) const;

  // A model is named by a string: an API's model name, or -- for a provider
  // that runs files on this machine -- a model asset's id (PhAiModelResource).
  virtual std::string defaultModel() const { return {}; }
  // The models are files here (assets of the project), so listing them is
  // quick and changes as they are imported: never cached.
  virtual bool modelsAreLocal() const { return false; }
  // Blocking when a service or a CLI is asked; `stop` ends it, with whatever
  // it knows by then.
  virtual std::vector<std::string>
  modelNames([[maybe_unused]] std::stop_token stop = {}) const {
    const std::string model = defaultModel();
    return model.empty() ? std::vector<std::string>{}
                         : std::vector<std::string>{model};
  }

  // Blocking single-shot completion, of request.model (empty = the default).
  virtual PhAiResponse complete(const PhAiRequest &request) = 0;

  // Called with each text delta as it is generated (streaming providers).
  using TokenCallback = std::function<void(const std::string &delta)>;

  // Streaming completion. The default runs complete() and emits the whole reply
  // once; providers that report supportsStreaming() override this to emit
  // tokens incrementally. The returned response still holds the full assembled
  // message.
  virtual PhAiResponse complete(const PhAiRequest &request,
                                const TokenCallback &onToken) {
    PhAiResponse r = complete(request);
    if (onToken && r.ok && !r.message.content.empty())
      onToken(r.message.content);
    return r;
  }

  // Embed text into a vector (for retrieval / RAG). Empty when unsupported.
  // Providers that report supportsEmbedding() override this.
  virtual std::vector<float> embed(const std::string &text) {
    (void)text;
    return {};
  }

  // An agent of its own (a CLI's), for a session on one of its models. Null
  // (default): the session runs the engine's tool loop over complete().
  virtual std::unique_ptr<PhAgentBackend>
  createAgent(const PhAgentEnvironment &environment);

  // What has to happen before this provider can run (a CLI's own login).
  // Null when nothing does.
  virtual std::shared_ptr<PhAiSignIn> signIn() const { return nullptr; }
};
