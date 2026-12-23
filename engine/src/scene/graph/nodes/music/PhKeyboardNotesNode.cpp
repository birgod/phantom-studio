#include "scene/graph/nodes/music/PhKeyboardNotesNode.hpp"

#include "audio/dsp/PhAudioNotes.hpp"
#include "core/PhObjectMeta.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/PhControlBoard.hpp"

#include <functional>
#include <utility>

namespace {

class KeysProcessor : public PhAudioProcessor {
private:
  std::shared_ptr<const PhAudioEventLog> _log;
  uint64_t _place;
  bool _silences = false;

public:
  explicit KeysProcessor(std::shared_ptr<const PhAudioEventLog> log)
      : _log(std::move(log)), _place(_log ? _log->end() : 0) {}

  void takeOver(PhAudioProcessor &previous) override {
    const auto *from = dynamic_cast<KeysProcessor *>(&previous);
    if (!from)
      return;
    if (from->_log == _log) {
      _place = from->_place;
      _silences = from->_silences;
    } else {
      _silences = true; // what the other keyboard held
    }
  }

  void process(const PhAudioProcessBlock &block) override {
    PhAudioEventList *out = block.eventsOut();
    if (!out)
      return;
    PhAudioEvent event;
    if (_silences) {
      event.type = PhAudioEventType::Silence;
      out->add(event);
      _silences = false;
    }
    int64_t frame = 0;
    while (_log && _log->read(_place, event, frame)) {
      event.offset = 0;
      out->add(event);
    }
  }
};

std::shared_ptr<const PhAudioEventLog> notesOf(const std::string &id) {
  const auto control = PhControlBoard::find(id);
  return control ? control->notes() : nullptr;
}

} // namespace

PhKeyboardNotesNode::PhKeyboardNotesNode()
    : PhSignalGraphNode("Keyboard Notes") {
  addEventOutput("notes");
}
PhKeyboardNotesNode::~PhKeyboardNotesNode() = default;

void PhKeyboardNotesNode::setTargetId(const std::string &id) {
  if (_targetId == id)
    return;
  _targetId = id;
  notifyPropertyChanged("targetId");
}

std::unique_ptr<PhAudioProcessor>
PhKeyboardNotesNode::createProcessor(const PhAudioProcessSetup &) const {
  return std::make_unique<KeysProcessor>(notesOf(_targetId));
}

uint64_t PhKeyboardNotesNode::processorSignature() const {
  // The keyboard may come after the sound, and be another by the same name.
  return std::hash<const void *>{}(notesOf(_targetId).get());
}

PH_REGISTRATION {
  PhType<PhKeyboardNotesNode>("KeyboardNotesNode")
      .module("SceneGraph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Music")
      .typeMeta(PhMeta::Description,
                "What is played on a Keyboard control of a panel, as notes.")
      .property("targetId", &PhKeyboardNotesNode::targetId,
                &PhKeyboardNotesNode::setTargetId)
      .meta(PhMeta::Ref, "object")
      .meta(PhMeta::Description, "The layer the keyboard is on.");
}
