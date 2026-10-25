#pragma once

#include "PhAiTypes.hpp"
#include "PhApi.hpp"
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <vector>

class PhAgentBackend;
class PhAiServer;
class PhAiSignIn;
class PhMcpServer;
class PhVoiceDetector;

// What a node or panel needs from a provider, to find or offer only those that
// can.
enum class PhAiNeed {
  Chat,
  Tools,
  Vision,
  Embedding,
  Transcription,
  VoiceActivity,
  Speech
};

// What an agent a provider creates is wired to.
struct PhAgentEnvironment {
  PhAiServer *ai = nullptr;
  PhMcpServer *mcp = nullptr; // where the engine's tools are; may be null
  std::string workingDirectory;
  int maxIterations = 8; // tool rounds per turn, for loops the engine runs
};

// Abstract AI backend, implemented by plugins and registered with PhAiServer.
// complete() is blocking; graph and editor callers run it off-thread
// (PhAsyncGraphNode / agent sessions). A provider that is itself an agent (a
// CLI with its own tool loop) says so by creating its own backend.
class PH_API PhAiProvider {
public:
  virtual ~PhAiProvider() = default;

  virtual std::string name() const = 0;
  virtual std::string displayName() const { return name(); }

  // Capability hints for model/feature selection. A provider that only
  // transcribes or embeds says it does not chat, and is then never anyone's
  // default for conversation.
  virtual bool supportsChat() const { return true; }
  virtual bool supportsTools() const { return false; }
  virtual bool supportsVision() const { return false; }
  // Reads attached files (a PDF) as documents, not as pictures of pages.
  virtual bool supportsDocuments() const { return false; }
  virtual bool supportsStreaming() const { return false; }
  virtual bool supportsEmbedding() const { return false; }
  virtual bool supportsTranscription() const { return false; }
  virtual bool supportsVoiceActivity() const { return false; }
  virtual bool supportsSpeech() const { return false; }
  bool can(PhAiNeed need) const;

  // A model is named by a string: an API's model name, or -- for a provider
  // that runs files on this machine -- a model asset's id (PhAiModelResource).
  virtual std::string defaultModel() const { return {}; }
  // The models are files here (assets of the project), so listing them is
  // quick and changes as they are imported: never cached.
  virtual bool modelsAreLocal() const { return false; }
  virtual std::vector<std::string> modelNames() const {
    const std::string model = defaultModel();
    return model.empty() ? std::vector<std::string>{}
                         : std::vector<std::string>{model};
  }

  // Blocking single-shot completion.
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

  // Speech to text: the words in a recording, as the response's message.
  // Providers that report supportsTranscription() override this.
  virtual PhAiResponse transcribe(const PhAiTranscriptionRequest &request);
  // The models that transcribe, the default first. Not modelNames(): those
  // are the ones that converse, and are rarely the same.
  virtual std::vector<std::string> transcriptionModelNames() const {
    return {};
  }

  // A detector that tells speech from the rest, for splitting a stream into
  // utterances (PhSpeechSegmenter); one per stream, of `model` (empty = this
  // provider's default). Null when this provider has none, or none it can
  // make here (no model file).
  virtual std::unique_ptr<PhVoiceDetector>
  createVoiceDetector(const std::string &model) const;
  // The models createVoiceDetector() takes, the default first.
  virtual std::vector<std::string> voiceModelNames() const { return {}; }

  // Text to speech. The sound is handed over as it is made -- mono, at the
  // rate it comes in -- so the first of it can be heard while the rest is
  // still being made; one that makes it whole hands it over once. `onAudio`
  // returning false means stop; called with no samples, it only asks that
  // (for a provider holding back what it has made). The response says
  // whether it worked.
  // Providers that report supportsSpeech() override this.
  using SpeechCallback =
      std::function<bool(std::span<const float> samples, int sampleRate)>;
  virtual PhAiResponse synthesize(const PhAiSpeechRequest &request,
                                  const SpeechCallback &onAudio);
  // The models that speak, the default first. Empty for a provider whose
  // voice says it all (VOICEVOX): a node then shows no model.
  virtual std::vector<std::string> speechModelNames() const { return {}; }
  // The voices `model` (empty = the default) speaks in, the default first.
  // May ask a server: a dropdown asks PhAiServer::knownVoices instead.
  virtual std::vector<PhAiVoice> speechVoices(const std::string &model) const {
    (void)model;
    return {};
  }
  virtual PhAiSpeechControls speechControls() const { return {}; }
  // Get `voice` ready (load its model, wake the server), so the first thing
  // said does not wait for it. Blocking; called off the graph thread.
  virtual void prepareSpeech(const std::string &model,
                             const std::string &voice) {
    (void)model;
    (void)voice;
  }

  // The agent a session talks to through this provider. The default runs the
  // engine's tool loop (PhApiAgent) over complete(), and needs the
  // environment's MCP server for the tools; null when it cannot run.
  virtual std::unique_ptr<PhAgentBackend>
  createAgent(const PhAgentEnvironment &environment);

  // What has to happen before this provider can run (a CLI's own login).
  // Null when nothing does.
  virtual std::shared_ptr<PhAiSignIn> signIn() const { return nullptr; }
};
