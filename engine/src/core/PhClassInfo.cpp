#include "PhClassInfo.hpp"
#include <cctype>

std::vector<PhParameterInfo>
PhParameterInfoParser::parse(const std::string &parametersStr) {
  std::vector<PhParameterInfo> params;

  std::string str = parametersStr;
  if (!str.empty() && str.front() == '(')
    str.erase(0, 1);
  if (!str.empty() && str.back() == ')')
    str.pop_back();

  std::vector<std::string> paramStrs = splitByComma(str);

  for (const auto &paramStr : paramStrs) {
    if (!paramStr.empty()) {
      params.push_back(parseOne(paramStr));
    }
  }

  return params;
}

PhParameterInfo PhParameterInfoParser::parseOne(const std::string &paramStr) {
  PhParameterInfo param;

  std::string str = trim(paramStr);

  size_t eqPos = findEquals(str);

  std::string declPart;
  if (eqPos != std::string::npos) {
    declPart = str.substr(0, eqPos);
    std::string defaultStr = trim(str.substr(eqPos + 1));
    param.defaultValue = parseDefaultValue(defaultStr);
  } else {
    declPart = str;
  }

  parseTypeAndName(declPart, param.typeName, param.name);

  return param;
}

PhVariant PhParameterInfoParser::parseDefaultValue(const std::string &str) {
  if (str == "nullptr" || str == "NULL")
    return PhVariant(nullptr);
  if (str == "true")
    return PhVariant(true);
  if (str == "false")
    return PhVariant(false);

  if (str.size() >= 2 && str.front() == '"' && str.back() == '"') {
    return PhVariant(str.substr(1, str.size() - 2));
  }

  try {
    if (str.find('.') != std::string::npos) {
      return PhVariant(std::stod(str));
    } else if (str.front() == '-') {
      return PhVariant(static_cast<int64_t>(std::stoll(str)));
    } else {
      return PhVariant(static_cast<int>(std::stol(str)));
    }
  } catch (...) {
    return PhVariant();
  }
}

std::vector<std::string>
PhParameterInfoParser::splitByComma(const std::string &str) {
  std::vector<std::string> result;
  std::string current;

  int depth = 0;
  bool inString = false;
  char stringChar = '\0';

  for (char c : str) {
    if (!inString && (c == '"' || c == '\'')) {
      inString = true;
      stringChar = c;
    } else if (inString && c == stringChar) {
      inString = false;
    } else if (!inString) {
      if (c == '(' || c == '<' || c == '{' || c == '[')
        depth++;
      else if (c == ')' || c == '>' || c == '}' || c == ']')
        depth--;
      else if (c == ',' && depth == 0) {
        result.push_back(trim(current));
        current.clear();
        continue;
      }
    }
    current += c;
  }

  if (!current.empty()) {
    result.push_back(trim(current));
  }

  return result;
}

size_t PhParameterInfoParser::findEquals(const std::string &str) {
  int depth = 0;
  bool inString = false;

  for (size_t i = 0; i < str.length(); ++i) {
    char c = str[i];
    if (!inString && (c == '"' || c == '\'')) {
      inString = true;
    } else if (inString && (c == '"' || c == '\'')) {
      inString = false;
    } else if (!inString) {
      if (c == '<' || c == '(')
        depth++;
      else if (c == '>' || c == ')')
        depth--;
      else if (c == '=' && depth == 0)
        return i;
    }
  }
  return std::string::npos;
}

void PhParameterInfoParser::parseTypeAndName(const std::string &decl,
                                             std::string &typeName,
                                             std::string &name) {
  std::string str = trim(decl);

  // Handle function pointer: type (*name)(params)
  size_t starPos = str.find("(*");
  if (starPos != std::string::npos) {
    size_t nameStart = starPos + 2;
    size_t nameEnd = str.find(')', nameStart);
    if (nameEnd != std::string::npos) {
      name = trim(str.substr(nameStart, nameEnd - nameStart));
      typeName =
          trim(str.substr(0, starPos)) + " (*)" + str.substr(nameEnd + 1);
      typeName = trim(typeName);
      return;
    }
  }

  // Handle array: type name[size]
  size_t bracketPos = str.find('[');
  if (bracketPos != std::string::npos) {
    // Find the identifier before the bracket
    size_t pos = bracketPos;
    while (pos > 0 && (std::isalnum(str[pos - 1]) || str[pos - 1] == '_')) {
      pos--;
    }
    name = str.substr(pos, bracketPos - pos);
    typeName = trim(str.substr(0, pos)) + str.substr(bracketPos);
    typeName = trim(typeName);
    return;
  }

  // Default handling for normal types
  size_t pos = str.length();
  while (pos > 0 && (std::isalnum(str[pos - 1]) || str[pos - 1] == '_')) {
    pos--;
  }

  name = str.substr(pos);
  typeName = trim(str.substr(0, pos));

  // Clean up type name
  while (!typeName.empty() &&
         (typeName.back() == '&' || typeName.back() == '*' ||
          typeName.back() == ' ')) {
    typeName.pop_back();
  }

  // Remove const prefix if present
  if (typeName.find("const ") == 0) {
    typeName = typeName.substr(6);
  }

  typeName = trim(typeName);
}

std::string PhParameterInfoParser::trim(const std::string &str) {
  size_t first = str.find_first_not_of(" \t\n\r");
  if (first == std::string::npos)
    return "";
  size_t last = str.find_last_not_of(" \t\n\r");
  return str.substr(first, (last - first + 1));
}
