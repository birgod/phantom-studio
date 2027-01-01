#include "PhPointSource.hpp"

#include "PhShaderCode.hpp"

#include <format>

namespace {

// The value of an argument out of what is bound for it.
std::string valueOf(const std::string &type, size_t index) {
  const std::string bits = std::format("phValues[{}]", index);
  if (type == "int")
    return std::format("asint({}.x)", bits);
  if (type == "bool")
    return std::format("({}.x != 0)", bits);
  constexpr const char *kParts[] = {"x", "xy", "xyz", "xyzw"};
  const int width = PhShaderCode::Argument{.name = {}, .type = type}.width();
  return std::format("asfloat({}.{})", bits, kParts[width - 1]);
}

} // namespace

PhShaderGraphCompiler::PointSource phPointSource(const std::string &code) {
  PhShaderGraphCompiler::PointSource source;
  const PhShaderCode read = PhShaderCode::read(code, PhShaderCode::Of::Point);
  source.error = read.error;
  if (source.error.empty() && read.arguments.size() > PhPointProgram::MaxValues)
    source.error = PhShaderCode::at(
        read.arguments[PhPointProgram::MaxValues].line,
        std::format("main has at most {} arguments after the point",
                    PhPointProgram::MaxValues));
  if (!source.error.empty())
    return source;

  source.program.usesPrevious = read.usesPrevious;
  source.program.usesNearby = read.usesNearby;
  source.program.goesOn = read.usesPrevious || read.usesClock;
  for (const auto &argument : read.arguments)
    source.program.values.push_back({argument.name, argument.type});

  // What is wrong with it the compiler says by this name (PhShaderCross).
  const auto place = [](int line) {
    return std::format("#line {} \"code:points\"\n", line);
  };
  std::string &to = source.code;
  if (read.usesPrevious)
    to += "#define PH_POINT_PREVIOUS\n";
  if (read.usesNearby)
    to += "#define PH_POINT_NEARBY\n";
  to += "#include \"point_code.hlsli\"\n#define main phMain\n"
        "namespace phCode\n{\n";
  to += place(1) + read.text + "\n";
  for (size_t i = 0; i < read.arguments.size(); ++i)
    if (const auto &argument = read.arguments[i]; !argument.otherwise.empty())
      to += place(argument.line) +
            std::format("{} phOtherwise{}() {{ return {}; }}\n", argument.type,
                        i, argument.otherwise);
  to += "}\n#line 1 \"points\"\n#undef main\n";
  for (const std::string &macro : read.macros)
    to += std::format("#undef {}\n", macro);

  to += "[numthreads(64, 1, 1)]\n"
        "void main(uint3 phThread : SV_DispatchThreadID)\n{\n"
        "    if (phThread.x >= phStep.x)\n        return;\n"
        "    index = phThread.x;\n    count = phStep.x;\n"
        "    frame = phStep.y;\n    time = phTimes.x;\n"
        "    deltaTime = phTimes.y;\n"
        "    Point phPoint = incoming(index);\n";
  if (read.usesNearby)
    to += "    nearbyReach = phTimes.z;\n";
  std::string given;
  for (size_t i = 0; i < read.arguments.size(); ++i) {
    const auto &argument = read.arguments[i];
    const std::string otherwise =
        argument.otherwise.empty() ? std::format("({})0", argument.type)
                                   : std::format("phCode::phOtherwise{}()", i);
    to += std::format("    {} phValue{} = {};\n    if (phHas({}))\n"
                      "        phValue{} = {};\n",
                      argument.type, i, otherwise, i, i,
                      valueOf(argument.type, i));
    given += std::format(", phValue{}", i);
  }
  to += std::format("    phCode::phMain(phPoint{});\n"
                    "    storePoint(phMade, phThread.x, phPoint);\n}}\n",
                    given);
  return source;
}
