#pragma once

#include "reflection/PhApi.hpp"

#include <vector>

// For each row of `cost` the column that gives the smallest total, each column
// taken at most once (the Hungarian algorithm, with potentials). Needs at least
// as many columns as rows: pad with columns of a cost that says "none".
PH_API std::vector<int>
phCheapestAssignment(const std::vector<std::vector<float>> &cost);
