#include "pixdb/image/brightness.hpp"

#include "duckdb/common/exception.hpp"

#include "stb_image.h"

#include <memory>

namespace duckdb {
namespace pixdb {

namespace {

constexpr idx_t MAX_IMAGE_FILE_BYTES = 256ULL * 1024ULL * 1024ULL;
constexpr uint64_t MAX_IMAGE_PIXELS = 100ULL * 1000ULL * 1000ULL;

string ReadWholeFile(FileSystem &fs, const string &path) {
	auto handle = fs.OpenFile(path, FileFlags::FILE_FLAGS_READ);
	auto size = handle->GetFileSize();
	if (size > MAX_IMAGE_FILE_BYTES) {
		throw InvalidInputException("pixdb_brightness image is larger than 256 MiB: '%s'", path);
	}
	string content;
	content.resize(size);
	idx_t offset = 0;
	while (offset < size) {
		auto bytes_read = handle->Read(&content[offset], size - offset);
		if (bytes_read <= 0) {
			break;
		}
		offset += static_cast<idx_t>(bytes_read);
	}
	content.resize(offset);
	return content;
}

} // namespace

double AverageBrightness(FileSystem &fs, const string &path) {
	auto content = ReadWholeFile(fs, path);
	auto *bytes = reinterpret_cast<const stbi_uc *>(content.data());
	auto length = static_cast<int>(content.size());
	int width = 0;
	int height = 0;
	int channels = 0;
	if (!stbi_info_from_memory(bytes, length, &width, &height, &channels)) {
		auto reason = stbi_failure_reason();
		throw InvalidInputException("pixdb_brightness could not read '%s': %s", path,
		                            reason ? reason : "unsupported image");
	}
	// stb reports a negative height for top-down BMP files.
	height = height < 0 ? -height : height;
	if (width <= 0 || height <= 0 || static_cast<uint64_t>(width) * static_cast<uint64_t>(height) > MAX_IMAGE_PIXELS) {
		throw InvalidInputException("pixdb_brightness image dimensions are not supported: '%s' (%dx%d)", path, width,
		                            height);
	}
	std::unique_ptr<stbi_uc, decltype(&stbi_image_free)> rgb(
	    stbi_load_from_memory(bytes, length, &width, &height, &channels, 3), stbi_image_free);
	if (!rgb) {
		auto reason = stbi_failure_reason();
		throw InvalidInputException("pixdb_brightness could not decode '%s': %s", path,
		                            reason ? reason : "decoder error");
	}
	auto pixel_count = static_cast<uint64_t>(width) * static_cast<uint64_t>(height);
	double total = 0;
	for (uint64_t index = 0; index < pixel_count; index++) {
		auto *pixel = rgb.get() + index * 3;
		total += 0.299 * pixel[0] + 0.587 * pixel[1] + 0.114 * pixel[2];
	}
	return total / static_cast<double>(pixel_count) / 255.0;
}

} // namespace pixdb
} // namespace duckdb
