#pragma once

#include <ai/PhAiProvider.hpp>
#include <serialization/PhArchive.hpp>

#include <string>

// Ollama's own chat API (/api/chat) in and out of the AI types. No network:
// the provider sends what this builds.
namespace PhOllamaProtocol {

// What Ollama is told besides the conversation. Zero is Ollama's own.
struct Options {
  bool thinking = false;
  // Tokens the model holds at once. Ollama's own is a few thousand on a small
  // machine, and what does not fit is cut from the start without a word: an
  // agent's tools and turns soon do not.
  int contextLength = 0;
  // How long the model stays loaded after a request; -1 for ever. Loading
  // takes seconds, which a scene that asks now and then would wait each time.
  int keepAliveMinutes = 0;
};

PhArchive buildChat(const PhAiRequest &request, const std::string &model,
                    const Options &options, bool stream);

// A whole reply, or the last of a stream's chunks with what came before
// gathered into it.
PhAiResponse readChat(const PhArchive &reply);

// A stream's lines (NDJSON) gathered as they come: the text is handed on as
// it is written, the calls and counts kept for the end.
class Stream {
private:
  std::string _pending;
  std::string _content;
  PhArchive _calls = PhArchive::array();
  PhArchive _last;
  std::string _error;
  PhAiProvider::TokenCallback _onToken;

  void line(const std::string &text);

public:
  explicit Stream(PhAiProvider::TokenCallback onToken)
      : _onToken(std::move(onToken)) {}
  void feed(const char *data, size_t size);
  PhAiResponse finish();
};

// What Ollama said went wrong ({"error": "..."}), or the body as it is.
std::string errorOf(const std::string &body);

} // namespace PhOllamaProtocol
