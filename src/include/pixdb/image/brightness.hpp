#pragma once

#include "duckdb/common/file_system.hpp"
#include "duckdb/common/string.hpp"

namespace duckdb {
namespace pixdb {

// Mean Rec. 601 luma of all pixels, from 0.0 (black) to 1.0 (white). Alpha is ignored. Animated GIFs use the first
// frame.
double AverageBrightness(FileSystem &fs, const string &path);

} // namespace pixdb
} // namespace duckdb
