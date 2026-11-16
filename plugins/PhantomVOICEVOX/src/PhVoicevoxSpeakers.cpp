#include "PhVoicevoxSpeakers.hpp"

#include "PhVoicevoxApi.hpp"

#include <chrono>
#include <map>
#include <mutex>
#include <thread>

namespace {
constexpr auto kKeepVoices = std::chrono::seconds(15);
constexpr auto kKeepNoVoices = std::chrono::seconds(2); // not started yet?

struct Question {
  std::vector<PhAiVoice> voices;
  bool known = false;
  bool asking = false; // the thread clears this as its last act
  std::chrono::steady_clock::time_point answeredAt;
  std::vector<std::function<void()>> waiting;
  std::thread thread;
};

std::mutex mutex;
std::map<std::string, Question> questions;
} // namespace

std::vector<PhAiVoice>
PhVoicevoxSpeakers::known(const std::string &engineUrl,
                          std::function<void()> whenKnown) {
  std::lock_guard lock(mutex);
  Question &question = questions[engineUrl];
  const bool fresh =
      question.known &&
      std::chrono::steady_clock::now() - question.answeredAt <
          (question.voices.empty() ? kKeepNoVoices : kKeepVoices);
  if (fresh || question.asking) {
    if (!fresh && whenKnown)
      question.waiting.push_back(std::move(whenKnown));
    return question.voices;
  }
  if (question.thread.joinable())
    question.thread.join(); // done: it cleared `asking`
  if (whenKnown)
    question.waiting.push_back(std::move(whenKnown));
  question.asking = true;
  question.thread = std::thread([engineUrl] {
    PhVoicevoxApi api;
    api.setEngineUrl(engineUrl);
    std::vector<PhAiVoice> voices = api.voices();
    std::vector<std::function<void()>> waiting;
    {
      std::lock_guard lock(mutex);
      Question &answer = questions[engineUrl];
      answer.voices = std::move(voices);
      answer.known = true;
      answer.answeredAt = std::chrono::steady_clock::now();
      waiting = std::move(answer.waiting);
    }
    for (const auto &callback : waiting)
      callback();
    std::lock_guard lock(mutex);
    questions[engineUrl].asking = false;
  });
  return question.voices;
}

void PhVoicevoxSpeakers::release() {
  std::map<std::string, Question> gone;
  {
    std::lock_guard lock(mutex);
    gone.swap(questions);
  }
  for (auto &[url, question] : gone)
    if (question.thread.joinable())
      question.thread.join();
}
