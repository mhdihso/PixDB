#pragma once

#include "duckdb/common/file_system.hpp"

namespace duckdb {
namespace pixdb {

struct ImageMetadata {
	string format;
	uint32_t width;
	uint32_t height;
	uint8_t channels;
	bool has_alpha;
};

// Returns an empty string when the file does not have a supported image signature.
string DetectImageFormat(FileHandle &handle);

// Reads image dimensions and channel information without decoding the full pixel buffer.
ImageMetadata ReadImageMetadata(FileHandle &handle, string format);

} // namespace pixdb
} // namespace duckdb
