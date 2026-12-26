import json
import os

from conan import ConanFile
from conan.errors import ConanException
from conan.tools.files import copy, get, load, save
from conan.tools.layout import basic_layout

required_conan_version = ">=2.1"

# Of each kind of weight where its characters begin, beside the place that may
# be a break, and how many they are: budoux/parser.py.
FEATURES = {
    "UW1": (-3, 1), "UW2": (-2, 1), "UW3": (-1, 1), "UW4": (0, 1), "UW5": (1, 1), "UW6": (2, 1),
    "BW1": (-2, 2), "BW2": (-1, 2), "BW3": (0, 2),
    "TW1": (-3, 3), "TW2": (-2, 3), "TW3": (-1, 3), "TW4": (0, 3),
}


# Not on conan-center, and in Python, Java and JavaScript only. The Japanese
# model as a table for C++: <budoux/ja.hpp>.
class BudouXConan(ConanFile):
    name = "budoux"
    description = "Weights that say where a Japanese text breaks into phrases"
    topics = ("japanese", "segmentation", "bunsetsu", "header-only")
    homepage = "https://github.com/google/budoux"
    license = "Apache-2.0"
    settings = "os", "arch", "compiler", "build_type"
    package_type = "header-library"
    no_copy_source = True

    def layout(self):
        basic_layout(self, src_folder="src")

    def package_id(self):
        self.info.clear()

    def source(self):
        get(self, **self.conan_data["sources"][self.version], strip_root=True)

    def _table(self, model):
        if set(model) - set(FEATURES):
            raise ConanException(f"weights of an unknown kind: {sorted(set(model) - set(FEATURES))}")
        lines = [
            f"// Made from budoux/models/ja.json of BudouX {self.version}, sorted by the characters.",
            "// Copyright 2021 Google LLC. Licensed under the Apache License, Version 2.0.",
            "#pragma once",
            "",
            "#include <cstddef>",
            "",
            "namespace budoux::ja {",
            "",
            "struct Weight {",
            "  char32_t text[3]; // 0 where it is shorter",
            "  int weight;",
            "};",
            "// Those of `length` characters that begin `from` beside the place.",
            "struct Feature {",
            "  int from;",
            "  int length;",
            "  const Weight *weights;",
            "  std::size_t count;",
            "};",
            "",
        ]
        kinds = [kind for kind in FEATURES if model.get(kind)]
        for kind in kinds:
            lines.append(f"inline constexpr Weight k{kind}[] = {{")
            for text, weight in sorted(model[kind].items(), key=lambda item: [ord(c) for c in item[0]]):
                if len(text) != FEATURES[kind][1]:
                    raise ConanException(f"{kind} is not of so many characters: {text!r}")
                points = [ord(c) for c in text] + [0] * (3 - len(text))
                lines.append("    {{%s}, %d}," % (", ".join("0x%04X" % p for p in points), weight))
            lines.append("};")
        lines += ["", "inline constexpr Feature kFeatures[] = {"]
        lines += [f"    {{{FEATURES[k][0]}, {FEATURES[k][1]}, k{k}, {len(model[k])}}}," for k in kinds]
        total = sum(sum(weights.values()) for weights in model.values())
        lines += [
            "};",
            "",
            "// It breaks where twice the weights of what is there come to more than this.",
            f"inline constexpr int kTotal = {total};",
            "",
            "} // namespace budoux::ja",
            "",
        ]
        return "\n".join(lines)

    def package(self):
        copy(self, "LICENSE", src=self.source_folder, dst=os.path.join(self.package_folder, "licenses"))
        model = json.loads(load(self, os.path.join(self.source_folder, "budoux", "models", "ja.json")))
        save(self, os.path.join(self.package_folder, "include", "budoux", "ja.hpp"), self._table(model))

    def package_info(self):
        self.cpp_info.set_property("cmake_file_name", "budoux")
        self.cpp_info.set_property("cmake_target_name", "budoux::budoux")
        self.cpp_info.bindirs = []
        self.cpp_info.libdirs = []
