#pragma once

#include "reflection/PhApi.hpp"

#include <map>
#include <string>
#include <string_view>
#include <vector>

// The names of a detector's classes, by the index its output gives. A model
// trained on its own data has its own: given with the model asset (Class
// Names), written into the model by the tool that trained it (an ONNX
// metadata entry), or in a file beside it. With none, a detector's classes are
// COCO's 80 -- what every published detector was trained on.
//
// An empty list stands for COCO's.

// The names in `text`, by index:
//   - one a line (a YOLO / Darknet .names, classes.txt, labels.txt), or
//     comma-separated on one line;
//   - a JSON list ["car", "kei"], or an object of index to name
//     {"0": "car"} -- also under "id2label" (a Hugging Face config.json) or
//     "names" -- or COCO's "categories" [{"id": 1, "name": "car"}], by id;
//   - a Python dict {0: 'car', 1: 'kei'} (what an Ultralytics export writes
//     into the model);
//   - YAML's names: [car, kei], or names: followed by "- car" or "0: car"
//     lines (a YOLO data.yaml).
// An index no name is given for is "". Empty when nothing reads as names.
PH_API std::vector<std::string> phParseClassNames(std::string_view text);

// The names a model says it has in its metadata: the first of "names",
// "classes", "labels", "class_names" and "id2label" that reads as names.
PH_API std::vector<std::string>
phClassNamesOfMetadata(const std::map<std::string, std::string> &metadata);

// The names in a file beside a model: <model>.names / .labels / .classes /
// .txt / .json, then classes.txt, labels.txt, names.txt, data.yaml in its
// folder. Empty when there is none.
PH_API std::vector<std::string>
phClassNamesBeside(const std::string &modelPath);

// The name of class `label`: of `names`, or COCO's when it is empty; "class N"
// for one it has no name for.
PH_API std::string phClassName(const std::vector<std::string> &names,
                               int label);

// The index of the class called `name` (any case, spaces around it ignored),
// or -1.
PH_API int phClassIndex(const std::vector<std::string> &names,
                        std::string_view name);

// "car, kei, trailer": the names, for a panel or a port.
PH_API std::string phJoinClassNames(const std::vector<std::string> &names);
