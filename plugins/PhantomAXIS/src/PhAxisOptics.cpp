#include "PhAxisOptics.hpp"

#include <serialization/PhArchive.hpp>
#include "PhAxisClient.hpp"

#include <algorithm>
#include <format>

namespace {

constexpr const char *kPath = "/axis-cgi/opticscontrol.cgi";
// 1.1 is what the oldest AXIS OS with the API answers; later ones take it too.
constexpr const char *kVersion = "1.1";

// The method asked, its `data` on success; on failure, null with `error` the
// camera's message.
PhArchive call(PhAxisClient &client, const char *method,
               const PhArchive &params, std::string &error) {
  PhArchive request = PhArchive::object(
      {{"apiVersion", kVersion}, {"context", "phantom"}, {"method", method}});
  if (!params.isNull())
    request["params"] = params;
  const PhAxisClient::Reply reply =
      client.post(kPath, request.toJson(), "application/json");
  if (reply.status == 0) {
    error = "The camera does not answer.";
    return {};
  }
  if (reply.status == 404) {
    error = "This camera has no Optics Control (no motorised lens).";
    return {};
  }
  if (reply.status != 200) {
    error = !client.problem().empty()
                ? client.problem()
                : std::format("The camera answered {} with HTTP {}.", method,
                              reply.status);
    return {};
  }
  const PhArchive answer = PhArchive::fromJson(reply.body);
  if (const PhArchive &failed = answer["error"]; failed.isObject()) {
    error = std::format("{}: {} ({})", method,
                        failed.value("message", "refused"),
                        failed.value("code", int64_t{0}));
    return {};
  }
  const PhArchive &data = answer["data"];
  if (!data.isObject()) {
    error = std::format("{}: the camera's answer is not one.", method);
    return {};
  }
  error.clear();
  return data;
}

// The first optics' entry of `data` ("optics": [{"opticsId": "0", ...}]).
const PhArchive *firstOptics(const PhArchive &data) {
  const PhArchive &list = data["optics"];
  if (!list.isArray() || list.empty())
    return nullptr;
  return &list[size_t{0}];
}

PhArchive forFirstOptics(PhArchive entry) {
  entry["opticsId"] = "0";
  return PhArchive::object({{"optics", PhArchive::array({std::move(entry)})}});
}

} // namespace

namespace PhAxisOpticsControl {

bool readCapabilities(PhAxisClient &client, PhAxisOptics &optics,
                      std::string &error) {
  const PhArchive data = call(client, "getCapabilities", {}, error);
  const PhArchive *first = firstOptics(data);
  if (!first) {
    if (error.empty())
      error = "The camera lists no lens it can move.";
    return false;
  }
  optics.zoom = optics.focus = false;
  if (const PhArchive &can = (*first)["capabilities"]; can.isArray())
    for (const PhArchive &c : can.elements()) {
      optics.zoom = optics.zoom || c.asString() == "zoom";
      optics.focus = optics.focus || c.asString() == "focus";
    }
  optics.maxMagnification = std::max(
      1.0f, static_cast<float>(first->value("maxMagnification", 1.0)));
  return true;
}

bool read(PhAxisClient &client, PhAxisOptics &optics, std::string &error) {
  const PhArchive data = call(client, "getOptics", {}, error);
  const PhArchive *first = firstOptics(data);
  if (!first) {
    if (error.empty())
      error = "The camera lists no lens.";
    return false;
  }
  optics.magnification =
      static_cast<float>(first->value("magnification", 1.0));
  optics.focusPosition =
      static_cast<float>(first->value("focusPosition", 0.0));
  optics.zoomMoving = first->value("zoomMoving", false);
  optics.focusMoving = first->value("focusMoving", false);
  return true;
}

bool setMagnification(PhAxisClient &client, float magnification,
                      std::string &error) {
  call(client, "setMagnification",
       forFirstOptics(PhArchive::object(
           {{"magnification", static_cast<double>(magnification)}})),
       error);
  return error.empty();
}

bool setFocus(PhAxisClient &client, float position, std::string &error) {
  call(client, "setFocus",
       forFirstOptics(PhArchive::object(
           {{"position", static_cast<double>(std::clamp(position, 0.0f,
                                                         1.0f))}})),
       error);
  return error.empty();
}

bool autofocus(PhAxisClient &client, std::string &error) {
  // "performAutofocus": the method table's "performAutoFocus" is refused as
  // not supported (AXIS OS 12.11).
  call(client, "performAutofocus", forFirstOptics(PhArchive::object()), error);
  return error.empty();
}

} // namespace PhAxisOpticsControl
