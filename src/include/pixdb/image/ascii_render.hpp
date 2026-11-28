#pragma once

#include "duckdb/common/file_system.hpp"
#include "duckdb/common/string.hpp"

namespace duckdb {
namespace pixdb {

struct AsciiRenderOptions {
	uint64_t width = 80;
	uint64_t height = 0; // zero preserves the aspect ratio
	string custom_map;   // darkest to lightest; empty selects a built-in map
	bool color = false;
	bool grayscale = false;
	bool negative = false;
	bool complex = false;
	bool braille = false;
	bool dither = false;
	uint64_t threshold = 128;
	bool flip_x = false;
	bool flip_y = false;
};

// Decodes the image at `path` through DuckDB's file system and renders it as text. Animated GIFs render their first
// frame. Every line, including the last, ends with a newline.
string RenderAsciiImage(FileSystem &fs, const string &path, const AsciiRenderOptions &options);

} // namespace pixdb
} // namespace duckdb
