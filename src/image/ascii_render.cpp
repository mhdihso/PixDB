#include "pixdb/image/ascii_render.hpp"

#include "duckdb/common/exception.hpp"

#include "stb_image.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <cstdint>
#include <memory>
#include <vector>

namespace duckdb {
namespace pixdb {

namespace {

constexpr idx_t MAX_IMAGE_FILE_BYTES = 256ULL * 1024ULL * 1024ULL;
constexpr uint64_t MAX_IMAGE_PIXELS = 100ULL * 1000ULL * 1000ULL;
// Terminal cells are roughly twice as tall as they are wide.
constexpr double CELL_ASPECT = 0.5;

const char *const DEFAULT_MAP = " .:-=+*#%@";
const char *const COMPLEX_MAP = " .'`^\",:;Il!i><~+_-?][}{1)(|\\/tfjrxnuvczXYUJCLQ0OZmwqpdbkhao*#MW&8%B@$";

struct Rgb {
	float r, g, b;
};

struct Pixels {
	int width = 0;
	int height = 0;
	std::vector<Rgb> data; // alpha is composited over black
};

string ReadWholeFile(FileSystem &fs, const string &path) {
	auto handle = fs.OpenFile(path, FileFlags::FILE_FLAGS_READ);
	auto size = handle->GetFileSize();
	if (size > MAX_IMAGE_FILE_BYTES) {
		throw InvalidInputException("pixdb_ascii image is larger than 256 MiB: '%s'", path);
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

Pixels DecodeImage(const string &content, const string &path) {
	auto *bytes = reinterpret_cast<const stbi_uc *>(content.data());
	auto length = static_cast<int>(content.size());
	int width = 0;
	int height = 0;
	int channels = 0;
	if (!stbi_info_from_memory(bytes, length, &width, &height, &channels)) {
		auto reason = stbi_failure_reason();
		throw InvalidInputException("pixdb_ascii could not read '%s': %s", path, reason ? reason : "unsupported image");
	}
	// stb reports a negative height for top-down BMP files.
	height = std::abs(height);
	if (width <= 0 || height <= 0 || static_cast<uint64_t>(width) * static_cast<uint64_t>(height) > MAX_IMAGE_PIXELS) {
		throw InvalidInputException("pixdb_ascii image dimensions are not supported: '%s' (%dx%d)", path, width,
		                            height);
	}
	// stb decodes the first frame of an animated GIF.
	std::unique_ptr<stbi_uc, decltype(&stbi_image_free)> rgba(
	    stbi_load_from_memory(bytes, length, &width, &height, &channels, 4), stbi_image_free);
	if (!rgba) {
		auto reason = stbi_failure_reason();
		throw InvalidInputException("pixdb_ascii could not decode '%s': %s", path, reason ? reason : "decoder error");
	}
	Pixels pixels;
	pixels.width = width;
	pixels.height = height;
	pixels.data.resize(static_cast<size_t>(width) * static_cast<size_t>(height));
	for (size_t index = 0; index < pixels.data.size(); index++) {
		auto *source = rgba.get() + index * 4;
		auto alpha = static_cast<float>(source[3]) / 255.0F;
		pixels.data[index] = {static_cast<float>(source[0]) * alpha, static_cast<float>(source[1]) * alpha,
		                      static_cast<float>(source[2]) * alpha};
	}
	return pixels;
}

// Averages the source rectangle that maps to each output cell (a box filter).
std::vector<Rgb> Resize(const Pixels &source, idx_t out_width, idx_t out_height) {
	std::vector<Rgb> result(out_width * out_height);
	for (idx_t y = 0; y < out_height; y++) {
		auto y0 = static_cast<idx_t>(static_cast<uint64_t>(y) * static_cast<uint64_t>(source.height) / out_height);
		auto y1 = static_cast<idx_t>(static_cast<uint64_t>(y + 1) * static_cast<uint64_t>(source.height) / out_height);
		y1 = std::max<idx_t>(y1, y0 + 1);
		y1 = std::min<idx_t>(y1, static_cast<idx_t>(source.height));
		y0 = std::min<idx_t>(y0, y1 - 1);
		for (idx_t x = 0; x < out_width; x++) {
			auto x0 = static_cast<idx_t>(static_cast<uint64_t>(x) * static_cast<uint64_t>(source.width) / out_width);
			auto x1 =
			    static_cast<idx_t>(static_cast<uint64_t>(x + 1) * static_cast<uint64_t>(source.width) / out_width);
			x1 = std::max<idx_t>(x1, x0 + 1);
			x1 = std::min<idx_t>(x1, static_cast<idx_t>(source.width));
			x0 = std::min<idx_t>(x0, x1 - 1);
			double r = 0;
			double g = 0;
			double b = 0;
			for (idx_t sy = y0; sy < y1; sy++) {
				for (idx_t sx = x0; sx < x1; sx++) {
					auto &pixel = source.data[sy * static_cast<idx_t>(source.width) + sx];
					r += pixel.r;
					g += pixel.g;
					b += pixel.b;
				}
			}
			auto count = static_cast<double>((y1 - y0) * (x1 - x0));
			result[y * out_width + x] = {static_cast<float>(r / count), static_cast<float>(g / count),
			                             static_cast<float>(b / count)};
		}
	}
	return result;
}

float Luminance(const Rgb &pixel) {
	return 0.299F * pixel.r + 0.587F * pixel.g + 0.114F * pixel.b;
}

uint8_t ToByte(float value) {
	return static_cast<uint8_t>(std::min(255.0F, std::max(0.0F, std::round(value))));
}

void AppendColor(string &line, const Rgb &pixel, bool grayscale) {
	auto red = ToByte(grayscale ? Luminance(pixel) : pixel.r);
	auto green = ToByte(grayscale ? Luminance(pixel) : pixel.g);
	auto blue = ToByte(grayscale ? Luminance(pixel) : pixel.b);
	line += "\x1b[38;2;" + std::to_string(red) + ";" + std::to_string(green) + ";" + std::to_string(blue) + "m";
}

void AppendUtf8(string &line, uint32_t code_point) {
	if (code_point < 0x80) {
		line += static_cast<char>(code_point);
	} else if (code_point < 0x800) {
		line += static_cast<char>(0xC0 | (code_point >> 6));
		line += static_cast<char>(0x80 | (code_point & 0x3F));
	} else {
		line += static_cast<char>(0xE0 | (code_point >> 12));
		line += static_cast<char>(0x80 | ((code_point >> 6) & 0x3F));
		line += static_cast<char>(0x80 | (code_point & 0x3F));
	}
}

string Assemble(std::vector<string> &lines, bool flip_y) {
	if (flip_y) {
		std::reverse(lines.begin(), lines.end());
	}
	string result;
	for (auto &line : lines) {
		result += line;
		result += '\n';
	}
	return result;
}

string RenderText(const Pixels &image, const AsciiRenderOptions &options) {
	auto columns = static_cast<idx_t>(options.width);
	idx_t rows = options.height;
	if (rows == 0) {
		auto scaled = std::round(static_cast<double>(columns) * static_cast<double>(image.height) * CELL_ASPECT /
		                         static_cast<double>(image.width));
		rows = std::max<idx_t>(1, static_cast<idx_t>(scaled));
	}
	auto cells = Resize(image, columns, rows);

	string ramp = !options.custom_map.empty() ? options.custom_map : (options.complex ? COMPLEX_MAP : DEFAULT_MAP);
	std::vector<string> lines;
	lines.reserve(rows);
	for (idx_t y = 0; y < rows; y++) {
		string line;
		bool colored = options.color || options.grayscale;
		for (idx_t out_x = 0; out_x < columns; out_x++) {
			auto x = options.flip_x ? columns - 1 - out_x : out_x;
			auto &pixel = cells[y * columns + x];
			auto level = Luminance(pixel) / 255.0F;
			if (options.negative) {
				level = 1.0F - level;
			}
			level = std::min(1.0F, std::max(0.0F, level));
			auto index = static_cast<size_t>(std::floor(level * static_cast<float>(ramp.size() - 1) + 0.5F));
			if (colored) {
				AppendColor(line, pixel, options.grayscale);
			}
			line += ramp[index];
		}
		if (colored) {
			line += "\x1b[0m";
		}
		lines.push_back(std::move(line));
	}
	return Assemble(lines, options.flip_y);
}

string RenderBraille(const Pixels &image, const AsciiRenderOptions &options) {
	auto columns = static_cast<idx_t>(options.width);
	auto pixel_width = columns * 2;
	idx_t rows = options.height;
	if (rows == 0) {
		auto scaled = std::ceil(static_cast<double>(pixel_width) * static_cast<double>(image.height) /
		                        static_cast<double>(image.width) / 4.0);
		rows = std::max<idx_t>(1, static_cast<idx_t>(scaled));
	}
	auto pixel_height = rows * 4;
	auto samples = Resize(image, pixel_width, pixel_height);

	std::vector<float> levels(samples.size());
	for (idx_t index = 0; index < samples.size(); index++) {
		levels[index] = Luminance(samples[index]);
		if (options.negative) {
			levels[index] = 255.0F - levels[index];
		}
	}
	std::vector<bool> dots(levels.size());
	if (options.dither) {
		// Floyd-Steinberg error diffusion against a mid-gray cut.
		for (idx_t y = 0; y < pixel_height; y++) {
			for (idx_t x = 0; x < pixel_width; x++) {
				auto index = y * pixel_width + x;
				auto old_value = levels[index];
				auto on = old_value >= 128.0F;
				dots[index] = on;
				auto error = old_value - (on ? 255.0F : 0.0F);
				if (x + 1 < pixel_width) {
					levels[index + 1] += error * 7.0F / 16.0F;
				}
				if (y + 1 < pixel_height) {
					if (x > 0) {
						levels[index + pixel_width - 1] += error * 3.0F / 16.0F;
					}
					levels[index + pixel_width] += error * 5.0F / 16.0F;
					if (x + 1 < pixel_width) {
						levels[index + pixel_width + 1] += error * 1.0F / 16.0F;
					}
				}
			}
		}
	} else {
		for (idx_t index = 0; index < levels.size(); index++) {
			dots[index] = levels[index] >= static_cast<float>(options.threshold);
		}
	}

	static constexpr std::array<std::array<uint32_t, 2>, 4> DOT_BITS = {
	    {{0x01, 0x08}, {0x02, 0x10}, {0x04, 0x20}, {0x40, 0x80}}};
	std::vector<string> lines;
	lines.reserve(rows);
	for (idx_t row = 0; row < rows; row++) {
		string line;
		for (idx_t out_column = 0; out_column < columns; out_column++) {
			auto column = options.flip_x ? columns - 1 - out_column : out_column;
			uint32_t bits = 0;
			for (idx_t dy = 0; dy < 4; dy++) {
				for (idx_t dx = 0; dx < 2; dx++) {
					auto sample_x = options.flip_x ? column * 2 + (1 - dx) : column * 2 + dx;
					if (dots[(row * 4 + dy) * pixel_width + sample_x]) {
						bits |= DOT_BITS[dy][dx];
					}
				}
			}
			AppendUtf8(line, 0x2800 + bits);
		}
		lines.push_back(std::move(line));
	}
	return Assemble(lines, options.flip_y);
}

} // namespace

string RenderAsciiImage(FileSystem &fs, const string &path, const AsciiRenderOptions &options) {
	auto content = ReadWholeFile(fs, path);
	auto image = DecodeImage(content, path);
	return options.braille ? RenderBraille(image, options) : RenderText(image, options);
}

} // namespace pixdb
} // namespace duckdb
