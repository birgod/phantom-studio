#include <core/PhLog.hpp>

#include <cstdlib>
#include <string>

#include <mujoco/mujoco.h>

namespace {

// As MuJoCo's own handler filters: a topic is heard only when asked for
// (MUJOCO_LOG_TOPICS), what has none always is.
bool isTopicEnabled(int topic) {
  return topic == 0 || (mju_getLogConfig().topics & (1 << (topic - 1))) != 0;
}

// Called from whichever thread MuJoCo is working on.
void logMujocoMessage(const mjLogMessage *message) {
  if (message->level < mjLOG_WARNING && !isTopicEnabled(message->topic))
    return;

  std::string text;
  if (message->func) {
    text += message->func;
    text += ": ";
  }
  text += message->subject;
  if (message->body && *message->body) {
    text += '\n';
    text += message->body;
  }

  switch (message->level) {
  case mjLOG_DEBUG:
    PH_LOG_DEBUG("MuJoCo: {}", text);
    break;
  case mjLOG_INFO:
    PH_LOG_INFO("MuJoCo: {}", text);
    break;
  case mjLOG_WARNING:
    PH_LOG_WARN("MuJoCo: {}", text);
    break;
  default:
    PH_LOG_CRITICAL("MuJoCo: {}", text);
    // ⚠️ An error must not return: MuJoCo goes on as if it could not have, with
    // the null or the index it has just refused. Its own handler exits too.
    std::exit(EXIT_FAILURE);
  }
}

// MuJoCo's own handler appends to MUJOCO_LOG.TXT in the working directory. In
// place for as long as this module is mapped, rather than from the plugin's
// initialize(): the tests compile these sources without the plugin, and once
// the module is unloaded MuJoCo must not call into it.
class MujocoLogRoute {
private:
  mjfLogHandler _previous;

public:
  MujocoLogRoute() : _previous(mju_setLogHandler(logMujocoMessage)) {}
  ~MujocoLogRoute() { mju_setLogHandler(_previous); }

  MujocoLogRoute(const MujocoLogRoute &) = delete;
  MujocoLogRoute &operator=(const MujocoLogRoute &) = delete;
};

const MujocoLogRoute mujocoLogRoute;

} // namespace
