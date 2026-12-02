#include "PhFeetechServos.hpp"

#include "PhStsProtocol.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <format>
#include <numbers>
#include <set>
#include <sstream>

namespace {

constexpr float kStepsPerRadian =
    kPhStsStepsPerTurn / (2.0f * std::numbers::pi_v<float>);
constexpr int kLastStep = kPhStsStepsPerTurn - 1;

std::vector<std::string> wordsOf(const std::string &line) {
  std::vector<std::string> words;
  std::istringstream in(line.substr(0, line.find('#')));
  for (std::string word; in >> word;)
    words.push_back(word);
  return words;
}

template <typename T> bool parse(const std::string &text, T &value) {
  const char *end = text.data() + text.size();
  const auto [at, error] = std::from_chars(text.data(), end, value);
  return error == std::errc() && at == end;
}

} // namespace

float PhFeetechServo::angleOf(int steps) const {
  const float angle = (steps - zero) / (kStepsPerRadian * ratio);
  return reversed ? -angle : angle;
}

int PhFeetechServo::stepsFor(float angle) const {
  const float steps =
      zero + (reversed ? -angle : angle) * kStepsPerRadian * ratio;
  return std::clamp(static_cast<int>(std::lround(steps)), 0, kLastStep);
}

float PhFeetechServo::speedOf(int stepsPerSecond) const {
  const float speed = stepsPerSecond / (kStepsPerRadian * ratio);
  return reversed ? -speed : speed;
}

int PhFeetechServo::stepsPerSecondFor(float speed) const {
  const float steps = (reversed ? -speed : speed) * kStepsPerRadian * ratio;
  return std::clamp(static_cast<int>(std::lround(steps)), -kPhFeetechMaxSpeed,
                    kPhFeetechMaxSpeed);
}

float PhFeetechServo::turnOf(long long steps) const {
  const float turn =
      static_cast<float>(steps / (double(kStepsPerRadian) * ratio));
  return reversed ? -turn : turn;
}

float PhFeetechServo::lowest() const {
  const float reach = std::min(angleOf(0), angleOf(kLastStep));
  return min ? std::max(*min, reach) : reach;
}

float PhFeetechServo::highest() const {
  const float reach = std::max(angleOf(0), angleOf(kLastStep));
  return max ? std::min(*max, reach) : reach;
}

std::vector<PhFeetechServo>
phFeetechParseServos(const std::string &text,
                     std::vector<std::string> *errors) {
  std::vector<PhFeetechServo> servos;
  std::set<int> ids;
  std::set<std::string> names;
  std::istringstream lines(text);
  int number = 0;
  for (std::string line; std::getline(lines, line);) {
    ++number;
    const auto words = wordsOf(line);
    if (words.empty())
      continue;
    const auto fail = [&](const std::string &why) {
      if (errors)
        errors->push_back(std::format("line {}: {}", number, why));
    };
    int id = 0;
    if (!parse(words[0], id) || id < 0 || id >= kPhStsBroadcast) {
      fail(std::format("'{}' is not a servo id (0-253)", words[0]));
      continue;
    }
    if (words.size() < 2) {
      fail("no name after the id");
      continue;
    }
    PhFeetechServo servo;
    servo.id = static_cast<uint8_t>(id);
    servo.name = words[1];
    bool ok = true;
    for (size_t i = 2; i < words.size() && ok; ++i) {
      const std::string &word = words[i];
      const size_t equals = word.find('=');
      const std::string key = word.substr(0, equals);
      const std::string value =
          equals == std::string::npos ? "" : word.substr(equals + 1);
      float angle = 0.0f;
      int gain = 0;
      const auto setGain = [&](std::optional<uint8_t> &to) {
        if (!parse(value, gain) || gain < 0 || gain > 255)
          return false;
        to = static_cast<uint8_t>(gain);
        return true;
      };
      if (word == "velocity") {
        servo.velocity = true;
      } else if (word == "reverse") {
        servo.reversed = true;
      } else if (key == "zero" && parse(value, servo.zero) && servo.zero >= 0 &&
                 servo.zero <= kLastStep) {
      } else if (key == "min" && parse(value, angle)) {
        servo.min = angle;
      } else if (key == "max" && parse(value, angle)) {
        servo.max = angle;
      } else if (key == "ratio" && parse(value, servo.ratio) &&
                 servo.ratio > 0.0f) {
      } else if (key == "torque" && parse(value, angle) && angle >= 0.0f &&
                 angle <= 1.0f) {
        servo.torque = angle;
      } else if ((key == "p" && setGain(servo.p)) ||
                 (key == "d" && setGain(servo.d)) ||
                 (key == "i" && setGain(servo.i))) {
      } else {
        fail(std::format("'{}' is not velocity, reverse, zero=<0-4095>, "
                         "min=<rad>, max=<rad>, ratio=<r>, p=, d=, i=<0-255> "
                         "or torque=<0-1>",
                         word));
        ok = false;
      }
    }
    if (!ok)
      continue;
    if (!ids.insert(servo.id).second) {
      fail(std::format("id {} is listed already", id));
      continue;
    }
    if (!names.insert(servo.name).second) {
      fail(std::format("'{}' is listed already", servo.name));
      continue;
    }
    servos.push_back(std::move(servo));
  }
  return servos;
}

std::string phFeetechSetZeros(const std::string &text,
                              const std::map<uint8_t, int> &zeros) {
  std::string out;
  std::istringstream lines(text);
  for (std::string line; std::getline(lines, line);) {
    if (!out.empty())
      out += '\n';
    const auto words = wordsOf(line);
    int id = -1;
    const auto zero =
        !words.empty() && parse(words[0], id) && id >= 0 && id < 256
            ? zeros.find(static_cast<uint8_t>(id))
            : zeros.end();
    if (zero == zeros.end()) {
      out += line;
      continue;
    }
    // The line's own words, the zero replaced (or added), its comment kept.
    const size_t hash = line.find('#');
    std::string rebuilt;
    bool placed = false;
    for (const auto &word : words) {
      if (!rebuilt.empty())
        rebuilt += ' ';
      if (word.rfind("zero=", 0) == 0) {
        rebuilt += std::format("zero={}", zero->second);
        placed = true;
      } else {
        rebuilt += word;
      }
    }
    if (!placed)
      rebuilt += std::format(" zero={}", zero->second);
    if (hash != std::string::npos)
      rebuilt += "  " + line.substr(hash);
    out += rebuilt;
  }
  if (!text.empty() && text.back() == '\n')
    out += '\n';
  return out;
}
