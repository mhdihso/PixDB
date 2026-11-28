#include "pixdb/image/metadata.hpp"

#include "duckdb/common/exception.hpp"

#include "stb_image.h"

#include <array>
#include <cstring>
#include <vector>

namespace duckdb {
namespace pixdb {

namespace {

struct StbiFileContext {
	explicit StbiFileContext(FileHandle &handle_p) : handle(handle_p) {
	}

	FileHandle &handle;
	string error;
	bool eof = false;
};

int StbiRead(void *user, char *data, int size) {
	auto &context = *static_cast<StbiFileContext *>(user);
	try {
		auto bytes_read = static_cast<int>(context.handle.Read(data, static_cast<idx_t>(size)));
		context.eof = bytes_read < size;
		return bytes_read;
	} catch (std::exception &exception) {
		context.error = exception.what();
		return 0;
	}
}

void StbiSkip(void *user, int count) {
	auto &context = *static_cast<StbiFileContext *>(user);
	try {
		auto position = static_cast<int64_t>(context.handle.SeekPosition());
		auto target = position + count;
		if (target < 0) {
			context.error = "image decoder attempted to seek before the start of the file";
			return;
		}
		context.handle.Seek(static_cast<idx_t>(target));
		context.eof = false;
	} catch (std::exception &exception) {
		context.error = exception.what();
	}
}

int StbiEof(void *user) {
	auto &context = *static_cast<StbiFileContext *>(user);
	return context.eof;
}

const stbi_io_callbacks STBI_CALLBACKS = {StbiRead, StbiSkip, StbiEof};

bool StartsWith(const std::array<uint8_t, 18> &header, idx_t bytes_read, const uint8_t *signature,
                idx_t signature_size) {
	return bytes_read >= signature_size && memcmp(header.data(), signature, signature_size) == 0;
}

// Reads exactly `size` bytes or reports failure.
bool ReadExact(FileHandle &handle, uint8_t *data, idx_t size) {
	idx_t total = 0;
	while (total < size) {
		auto bytes_read = handle.Read(data + total, size - total);
		if (bytes_read <= 0) {
			return false;
		}
		total += static_cast<idx_t>(bytes_read);
	}
	return true;
}

// Skips a chain of GIF data sub-blocks, each prefixed by its length, up to the zero-length terminator.
bool SkipGifSubBlocks(FileHandle &handle) {
	while (true) {
		uint8_t length = 0;
		if (!ReadExact(handle, &length, 1)) {
			return false;
		}
		if (length == 0) {
			return true;
		}
		handle.Seek(handle.SeekPosition() + length);
	}
}

// stb always reports four channels for GIF, so inspect the file for a transparent color in any frame.
bool GifHasTransparency(FileHandle &handle) {
	std::array<uint8_t, 13> screen {};
	handle.Reset();
	if (!ReadExact(handle, screen.data(), screen.size())) {
		return false;
	}
	if (screen[10] & 0x80) {
		handle.Seek(handle.SeekPosition() + 3ULL * (1ULL << ((screen[10] & 0x07) + 1)));
	}
	while (true) {
		uint8_t block = 0;
		if (!ReadExact(handle, &block, 1)) {
			return false;
		}
		if (block == 0x21) { // extension
			uint8_t label = 0;
			uint8_t length = 0;
			if (!ReadExact(handle, &label, 1) || !ReadExact(handle, &length, 1)) {
				return false;
			}
			if (label == 0xF9 && length >= 1) { // graphic control extension
				std::array<uint8_t, 255> body {};
				if (!ReadExact(handle, body.data(), length)) {
					return false;
				}
				if (body[0] & 0x01) {
					return true;
				}
			} else {
				handle.Seek(handle.SeekPosition() + length);
			}
			if (!SkipGifSubBlocks(handle)) {
				return false;
			}
		} else if (block == 0x2C) { // image descriptor
			std::array<uint8_t, 9> descriptor {};
			if (!ReadExact(handle, descriptor.data(), descriptor.size())) {
				return false;
			}
			if (descriptor[8] & 0x80) {
				handle.Seek(handle.SeekPosition() + 3ULL * (1ULL << ((descriptor[8] & 0x07) + 1)));
			}
			uint8_t minimum_code_size = 0;
			if (!ReadExact(handle, &minimum_code_size, 1) || !SkipGifSubBlocks(handle)) {
				return false;
			}
		} else {
			return false; // trailer (0x3B) or malformed data
		}
	}
}

uint16_t ReadU16(const uint8_t *data, bool big_endian) {
	return big_endian ? static_cast<uint16_t>((data[0] << 8) | data[1])
	                  : static_cast<uint16_t>((data[1] << 8) | data[0]);
}

uint32_t ReadU32(const uint8_t *data, bool big_endian) {
	return big_endian ? (static_cast<uint32_t>(data[0]) << 24) | (static_cast<uint32_t>(data[1]) << 16) |
	                        (static_cast<uint32_t>(data[2]) << 8) | static_cast<uint32_t>(data[3])
	                  : (static_cast<uint32_t>(data[3]) << 24) | (static_cast<uint32_t>(data[2]) << 16) |
	                        (static_cast<uint32_t>(data[1]) << 8) | static_cast<uint32_t>(data[0]);
}

// Finds the Orientation tag (0x0112) in the first IFD of an EXIF TIFF block. Returns zero if absent or invalid.
uint8_t ParseExifOrientation(const std::vector<uint8_t> &exif) {
	if (exif.size() < 14 || memcmp(exif.data(), "Exif\0\0", 6) != 0) {
		return 0;
	}
	auto *tiff = exif.data() + 6;
	auto tiff_size = exif.size() - 6;
	bool big_endian;
	if (tiff[0] == 'M' && tiff[1] == 'M') {
		big_endian = true;
	} else if (tiff[0] == 'I' && tiff[1] == 'I') {
		big_endian = false;
	} else {
		return 0;
	}
	if (ReadU16(tiff + 2, big_endian) != 42) {
		return 0;
	}
	auto ifd_offset = static_cast<uint64_t>(ReadU32(tiff + 4, big_endian));
	if (ifd_offset + 2 > tiff_size) {
		return 0;
	}
	auto entry_count = ReadU16(tiff + ifd_offset, big_endian);
	for (uint32_t entry = 0; entry < entry_count; entry++) {
		auto entry_offset = ifd_offset + 2 + static_cast<uint64_t>(entry) * 12;
		if (entry_offset + 12 > tiff_size) {
			return 0;
		}
		auto *record = tiff + entry_offset;
		if (ReadU16(record, big_endian) != 0x0112) {
			continue;
		}
		// Orientation is a SHORT with a single value stored inline.
		if (ReadU16(record + 2, big_endian) != 3 || ReadU32(record + 4, big_endian) != 1) {
			return 0;
		}
		auto value = ReadU16(record + 8, big_endian);
		return value >= 1 && value <= 8 ? static_cast<uint8_t>(value) : 0;
	}
	return 0;
}

// Walks JPEG marker segments looking for the EXIF APP1 block.
uint8_t ReadJpegOrientation(FileHandle &handle) {
	constexpr idx_t MAX_EXIF_SEGMENT_BYTES = 64ULL * 1024ULL;
	handle.Reset();
	std::array<uint8_t, 2> marker {};
	if (!ReadExact(handle, marker.data(), 2) || marker[0] != 0xFF || marker[1] != 0xD8) {
		return 0;
	}
	while (true) {
		// Markers are 0xFF followed by a non-0xFF code; extra 0xFF bytes are padding.
		uint8_t byte = 0;
		do {
			if (!ReadExact(handle, &byte, 1)) {
				return 0;
			}
		} while (byte != 0xFF);
		uint8_t code = 0xFF;
		while (code == 0xFF) {
			if (!ReadExact(handle, &code, 1)) {
				return 0;
			}
		}
		if (code == 0xD9 || code == 0xDA) {
			return 0; // end of image or start of scan: no EXIF before pixel data
		}
		if (code == 0x01 || (code >= 0xD0 && code <= 0xD7)) {
			continue; // standalone markers without a length
		}
		std::array<uint8_t, 2> length_bytes {};
		if (!ReadExact(handle, length_bytes.data(), 2)) {
			return 0;
		}
		idx_t segment_size = ReadU16(length_bytes.data(), true);
		if (segment_size < 2) {
			return 0;
		}
		segment_size -= 2;
		if (code == 0xE1 && segment_size <= MAX_EXIF_SEGMENT_BYTES) {
			std::vector<uint8_t> segment(segment_size);
			if (!ReadExact(handle, segment.data(), segment_size)) {
				return 0;
			}
			auto orientation = ParseExifOrientation(segment);
			if (orientation != 0 || (segment.size() >= 6 && memcmp(segment.data(), "Exif\0\0", 6) == 0)) {
				return orientation;
			}
		} else {
			handle.Seek(handle.SeekPosition() + segment_size);
		}
	}
}

} // namespace

string DetectImageFormat(FileHandle &handle) {
	static constexpr uint8_t PNG_SIGNATURE[] = {0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A};
	static constexpr uint8_t JPEG_SIGNATURE[] = {0xFF, 0xD8, 0xFF};
	static constexpr uint8_t GIF87A_SIGNATURE[] = {'G', 'I', 'F', '8', '7', 'a'};
	static constexpr uint8_t GIF89A_SIGNATURE[] = {'G', 'I', 'F', '8', '9', 'a'};
	static constexpr uint8_t BMP_SIGNATURE[] = {'B', 'M'};

	handle.Reset();
	std::array<uint8_t, 18> header {};
	auto bytes_read = static_cast<idx_t>(handle.Read(header.data(), header.size()));
	handle.Reset();

	if (StartsWith(header, bytes_read, PNG_SIGNATURE, sizeof(PNG_SIGNATURE))) {
		return "png";
	}
	if (StartsWith(header, bytes_read, JPEG_SIGNATURE, sizeof(JPEG_SIGNATURE))) {
		return "jpeg";
	}
	if (StartsWith(header, bytes_read, GIF87A_SIGNATURE, sizeof(GIF87A_SIGNATURE)) ||
	    StartsWith(header, bytes_read, GIF89A_SIGNATURE, sizeof(GIF89A_SIGNATURE))) {
		return "gif";
	}
	if (StartsWith(header, bytes_read, BMP_SIGNATURE, sizeof(BMP_SIGNATURE)) && bytes_read >= 18) {
		// Also check the DIB header size so text that merely starts with "BM" is not taken for a bitmap.
		auto dib_size = ReadU32(header.data() + 14, false);
		if (dib_size == 12 || dib_size == 40 || dib_size == 52 || dib_size == 56 || dib_size == 64 || dib_size == 108 ||
		    dib_size == 124) {
			return "bmp";
		}
	}
	return string();
}

ImageMetadata ReadImageMetadata(FileHandle &handle, string format) {
	handle.Reset();
	StbiFileContext context(handle);
	int width = 0;
	int height = 0;
	int channels = 0;
	if (!stbi_info_from_callbacks(&STBI_CALLBACKS, &context, &width, &height, &channels)) {
		if (!context.error.empty()) {
			throw IOException("could not read image header: %s", context.error);
		}
		auto reason = stbi_failure_reason();
		throw InvalidInputException("invalid %s image: %s", format, reason ? reason : "unknown decoder error");
	}
	auto normalized_height = static_cast<int64_t>(height);
	if (format == "bmp" && normalized_height < 0) {
		normalized_height = -normalized_height;
	}
	if (width <= 0 || normalized_height <= 0 || channels <= 0 || channels > 4) {
		throw InvalidInputException("invalid %s image metadata (width=%d, height=%d, channels=%d)", format, width,
		                            height, channels);
	}

	if (format == "gif") {
		channels = GifHasTransparency(handle) ? 4 : 3;
	}
	uint8_t orientation = 0;
	if (format == "jpeg") {
		orientation = ReadJpegOrientation(handle);
	}

	ImageMetadata result;
	result.format = std::move(format);
	result.width = static_cast<uint32_t>(width);
	result.height = static_cast<uint32_t>(normalized_height);
	result.channels = static_cast<uint8_t>(channels);
	result.has_alpha = channels == 2 || channels == 4;
	result.orientation = orientation;
	return result;
}

} // namespace pixdb
} // namespace duckdb
