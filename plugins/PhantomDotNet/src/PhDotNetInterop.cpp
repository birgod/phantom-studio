#include "PhDotNetInterop.hpp"

#include <PhLog.hpp>
#include <PhObject.hpp>
#include <PhScriptOutput.hpp>
#include <PhVariant.hpp>

#include <cstring>
#include <string>
#include <vector>

namespace {

char *duplicate(const std::string &text) {
  char *copy = new char[text.size() + 1];
  std::memcpy(copy, text.c_str(), text.size() + 1);
  return copy;
}

PhDotNetValue toInterop(const PhVariant &value) {
  PhDotNetValue out{};
  out.type = PhDotNetValue_Null;
  if (!value.isValid() || value.isNull())
    return out;

  switch (value.getValueType()) {
  case PhVariant::ValueType::BOOL:
    out.type = PhDotNetValue_Bool;
    out.integer = value.toBool() ? 1 : 0;
    return out;
  case PhVariant::ValueType::FLOAT:
  case PhVariant::ValueType::DOUBLE:
    out.type = PhDotNetValue_Double;
    out.number = value.toDouble();
    return out;
  case PhVariant::ValueType::STRING:
    out.type = PhDotNetValue_String;
    out.text = duplicate(value.toString());
    return out;
  default:
    break;
  }

  // Objects come across as a bare pointer; the managed side wraps it.
  if (auto shared = value.getObjectRef()) {
    out.type = PhDotNetValue_Object;
    out.object = shared.get();
    return out;
  }
  if (void *raw = value.getRawPtr()) {
    out.type = PhDotNetValue_Object;
    out.object = raw;
    return out;
  }

  out.type = PhDotNetValue_Int;
  out.integer = value.toInteger();
  return out;
}

PhVariant fromInterop(const PhDotNetValue &value) {
  switch (value.type) {
  case PhDotNetValue_Bool:
    return PhVariant(value.integer != 0);
  case PhDotNetValue_Int:
    return PhVariant(value.integer);
  case PhDotNetValue_Double:
    return PhVariant(value.number);
  case PhDotNetValue_String:
    return PhVariant(std::string(value.text ? value.text : ""));
  case PhDotNetValue_Object:
    return PhVariant(static_cast<PhObject *>(value.object));
  default:
    return PhVariant();
  }
}

PhDotNetValue apiGetProperty(void *object, const char *name) {
  auto *target = static_cast<PhObject *>(object);
  if (!target || !name)
    return PhDotNetValue{};
  try {
    return toInterop(target->getProperty(name));
  } catch (const std::exception &e) {
    PH_LOG_ERROR("DotNet get '{}' failed: {}", name, e.what());
    return PhDotNetValue{};
  }
}

int32_t apiSetProperty(void *object, const char *name, PhDotNetValue value) {
  auto *target = static_cast<PhObject *>(object);
  if (!target || !name)
    return 0;
  try {
    return target->setProperty(name, fromInterop(value)) ? 1 : 0;
  } catch (const std::exception &e) {
    PH_LOG_ERROR("DotNet set '{}' failed: {}", name, e.what());
    return 0;
  }
}

PhDotNetValue apiCallMethod(void *object, const char *name,
                            const PhDotNetValue *args, int32_t argCount) {
  auto *target = static_cast<PhObject *>(object);
  if (!target || !name)
    return PhDotNetValue{};
  try {
    std::vector<PhVariant> converted;
    converted.reserve(argCount > 0 ? size_t(argCount) : 0);
    for (int32_t i = 0; i < argCount; ++i)
      converted.push_back(fromInterop(args[i]));
    return toInterop(target->invoke(name, converted));
  } catch (const std::exception &e) {
    PH_LOG_ERROR("DotNet call '{}' failed: {}", name, e.what());
    return PhDotNetValue{};
  }
}

const char *apiTypeName(void *object) {
  auto *target = static_cast<PhObject *>(object);
  return target ? duplicate(target->getTypeName()) : nullptr;
}

void apiFreeString(const char *text) { delete[] text; }

// Everything a C# script prints, assembled into lines.
PhScriptOutput &scriptOutput() {
  static PhScriptOutput output("csharp");
  return output;
}

void apiOutput(int32_t stream, const char *text) {
  if (!text)
    return;
  scriptOutput().write(stream == 1 ? PhScriptOutput::Stream::Error
                                   : PhScriptOutput::Stream::Out,
                       text);
}

void apiLog(int32_t level, const char *message) {
  if (!message)
    return;
  switch (level) {
  case 0:
    PH_LOG_DEBUG("DotNet: {}", message);
    break;
  case 2:
    PH_LOG_WARN("DotNet: {}", message);
    break;
  case 3:
    PH_LOG_ERROR("DotNet: {}", message);
    break;
  default:
    PH_LOG_INFO("DotNet: {}", message);
    break;
  }
}

} // namespace

PhDotNetValue phToDotNetValue(const PhVariant &value) {
  return toInterop(value);
}

PhVariant phFromDotNetValue(const PhDotNetValue &value) {
  return fromInterop(value);
}

void phFreeDotNetString(const char *text) { delete[] text; }

void phFlushDotNetOutput() { scriptOutput().flush(); }

extern "C" const PhDotNetHostApi *phDotNetHostApi() {
  static const PhDotNetHostApi api{
      apiGetProperty, apiSetProperty, apiCallMethod, apiTypeName,
      apiFreeString,  apiLog,         apiOutput};
  return &api;
}
