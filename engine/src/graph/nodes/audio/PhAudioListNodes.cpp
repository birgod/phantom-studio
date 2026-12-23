#include "graph/nodes/audio/PhAudioListNodes.hpp"

#include "audio/PhAudioBuffer.hpp"
#include "graph/PhGraphPort.hpp"
#include "graph/PhGraphValue.hpp"
#include "graph/PhListValue.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <cmath>
#include <utility>
#include <vector>

// --- Audio to List -----------------------------------------------------------

PhAudioToListNode::PhAudioToListNode() {
  setName("Audio to List");
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  addInput("audio", "audio");
  addInput("start", "number");
  addInput("length", "number");
  addOutput("list", "json");
  addOutput("sampleRate", "number");
}

void PhAudioToListNode::setChannel(int channel) {
  channel = std::max(channel, 0);
  if (_channel == channel)
    return;
  _channel = channel;
  notifyPropertyChanged("channel");
}

void PhAudioToListNode::process() {
  const auto audio = findInput("audio")->value().getAs<PhAudioBuffer>();
  PhValueList list;
  if (audio && audio->isValid() && _channel <= audio->channels()) {
    const double rate = audio->sampleRate();
    const double frames = audio->frameCount();
    const auto framesOf = [&](const char *input, double otherwise) {
      const PhVariant &seconds = findInput(input)->value();
      const double count =
          seconds.isNumeric() ? std::round(seconds.toReal() * rate) : otherwise;
      return std::isnan(count) ? otherwise : count;
    };
    const double start = std::clamp(framesOf("start", 0.0), 0.0, frames);
    const double length = std::clamp(framesOf("length", frames), 0.0,
                                     std::min<double>(frames - start, kMost));
    const auto channels = static_cast<size_t>(audio->channels());
    const auto from = static_cast<size_t>(start);
    const auto count = static_cast<size_t>(length);
    list.reserve(count);
    for (size_t frame = from; frame < from + count; ++frame) {
      const float *samples = audio->samples().data() + frame * channels;
      double value = 0.0;
      if (_channel > 0) {
        value = samples[_channel - 1];
      } else {
        for (size_t c = 0; c < channels; ++c)
          value += samples[c];
        value /= static_cast<double>(channels);
      }
      list.emplace_back(value);
    }
  }
  findOutput("list")->setValue(phListValue(std::move(list)));
  findOutput("sampleRate")
      ->setValue(PhVariant(int64_t{audio ? audio->sampleRate() : 0}));
}

// --- List to Audio -----------------------------------------------------------

PhListToAudioNode::PhListToAudioNode() {
  setName("List to Audio");
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  addInput("list", "json");
  addOutput("audio", "audio");
  addOutput("duration", "number");
}

void PhListToAudioNode::setSampleRate(int rate) {
  rate = std::clamp(rate, 1000, 384000);
  if (_sampleRate == rate)
    return;
  _sampleRate = rate;
  notifyPropertyChanged("sampleRate");
}

void PhListToAudioNode::process() {
  constexpr size_t kMostChannels = 64;
  std::vector<PhValueList> channels;
  PhValueList items = phItemsOf(findInput("list")->value());
  if (!items.empty() && items.front().getAs<PhValueList>()) {
    for (const PhVariant &item : items)
      if (channels.size() < kMostChannels)
        channels.push_back(phItemsOf(item));
  } else {
    channels.push_back(std::move(items));
  }
  size_t frames = 0;
  for (const PhValueList &channel : channels)
    frames = std::max(frames, channel.size());

  std::vector<float> samples(frames * channels.size(), 0.0f);
  for (size_t c = 0; c < channels.size(); ++c)
    for (size_t frame = 0; frame < channels[c].size(); ++frame) {
      const PhVariant &item = channels[c][frame];
      // What is no number is silence, and never reaches a loudspeaker.
      const auto value =
          item.isNumeric() ? static_cast<float>(item.toReal()) : 0.0f;
      samples[frame * channels.size() + c] =
          std::isfinite(value) ? value : 0.0f;
    }
  const auto audio = std::make_shared<PhAudioBuffer>(
      std::move(samples), static_cast<int>(channels.size()), _sampleRate);
  findOutput("audio")->setValue(audio->isValid() ? PhVariant(audio)
                                                 : PhVariant());
  findOutput("duration")
      ->setValue(PhVariant(audio->isValid() ? audio->duration() : 0.0));
}

PH_REGISTRATION {
  PhType<PhAudioToListNode>("AudioToListNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Audio")
      .typeMeta(PhMeta::Label, "Audio to List")
      .typeMeta(PhMeta::Description,
                "The samples of audio as a list of numbers: length seconds of "
                "it from start on, or all that follow.")
      .property("channel", &PhAudioToListNode::channel,
                &PhAudioToListNode::setChannel)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Description,
            "Which channel, 1 for the first. 0 mixes all of them.");

  PhType<PhListToAudioNode>("ListToAudioNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Audio")
      .typeMeta(PhMeta::Label, "List to Audio")
      .typeMeta(PhMeta::Description,
                "A list of numbers as audio, a sample each. A list of lists "
                "has a channel for each.")
      .property("sampleRate", &PhListToAudioNode::sampleRate,
                &PhListToAudioNode::setSampleRate)
      .meta(PhMeta::Min, 1000)
      .meta(PhMeta::Max, 384000)
      .meta(PhMeta::Unit, "Hz")
      .meta(PhMeta::Description, "How many numbers are a second of it.");
}
