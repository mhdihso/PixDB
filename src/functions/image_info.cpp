#include "pixdb/functions/image_info.hpp"

#include "pixdb/image/metadata.hpp"

#include "duckdb/common/error_data.hpp"
#include "duckdb/common/exception.hpp"
#include "duckdb/common/file_system.hpp"
#include "duckdb/common/types/value.hpp"
#include "duckdb/function/scalar_function.hpp"
#include "duckdb/main/client_context.hpp"
#include "duckdb/main/extension/extension_loader.hpp"

namespace duckdb {
namespace pixdb {

namespace {

LogicalType ImageInfoType() {
	child_list_t<LogicalType> children;
	children.emplace_back("format", LogicalType::VARCHAR);
	children.emplace_back("width", LogicalType::UINTEGER);
	children.emplace_back("height", LogicalType::UINTEGER);
	children.emplace_back("channels", LogicalType::UTINYINT);
	children.emplace_back("has_alpha", LogicalType::BOOLEAN);
	children.emplace_back("size", LogicalType::UBIGINT);
	children.emplace_back("last_modified", LogicalType::TIMESTAMP);
	children.emplace_back("orientation", LogicalType::UTINYINT);
	return LogicalType::STRUCT(std::move(children));
}

Value ReadImageInfo(ClientContext &context, const string &path) {
	if (FileSystem::IsRemoteFile(path)) {
		throw NotImplementedException("pixdb_image_info currently supports local files only");
	}
	auto &fs = FileSystem::GetFileSystem(context);
	auto handle = fs.OpenFile(path, FileFlags::FILE_FLAGS_READ);
	auto format = DetectImageFormat(*handle);
	if (format.empty()) {
		throw InvalidInputException(
		    "pixdb_image_info: unsupported image format in '%s'; expected JPEG, PNG, GIF, or BMP", path);
	}
	ImageMetadata metadata;
	try {
		metadata = ReadImageMetadata(*handle, std::move(format));
	} catch (std::exception &exception) {
		ErrorData error(exception);
		throw InvalidInputException("pixdb_image_info failed for '%s': %s", path, error.RawMessage());
	}
	Value last_modified(LogicalType::TIMESTAMP);
	try {
		last_modified = Value::TIMESTAMP(fs.GetLastModifiedTime(*handle));
	} catch (std::exception &) {
		// Some file systems cannot report modification times.
	}
	child_list_t<Value> children;
	children.emplace_back("format", Value(metadata.format));
	children.emplace_back("width", Value::UINTEGER(metadata.width));
	children.emplace_back("height", Value::UINTEGER(metadata.height));
	children.emplace_back("channels", Value::UTINYINT(metadata.channels));
	children.emplace_back("has_alpha", Value::BOOLEAN(metadata.has_alpha));
	children.emplace_back("size", Value::UBIGINT(handle->GetFileSize()));
	children.emplace_back("last_modified", std::move(last_modified));
	children.emplace_back("orientation", metadata.orientation == 0 ? Value(LogicalType::UTINYINT)
	                                                               : Value::UTINYINT(metadata.orientation));
	return Value::STRUCT(std::move(children));
}

void ImageInfoFunction(DataChunk &args, ExpressionState &state, Vector &result) {
	auto &context = state.GetContext();
	UnifiedVectorFormat format;
	args.data[0].ToUnifiedFormat(args.size(), format);
	auto paths = UnifiedVectorFormat::GetData<string_t>(format);
	for (idx_t row = 0; row < args.size(); row++) {
		auto index = format.sel->get_index(row);
		if (!format.validity.RowIsValid(index)) {
			result.SetValue(row, Value(ImageInfoType()));
			continue;
		}
		result.SetValue(row, ReadImageInfo(context, paths[index].GetString()));
	}
}

} // namespace

void RegisterImageInfoFunction(ExtensionLoader &loader) {
	// File contents can change between calls, so the function must not be constant-folded or cached.
	ScalarFunction function("pixdb_image_info", {LogicalType::VARCHAR}, ImageInfoType(), ImageInfoFunction);
	function.SetVolatile();
	function.SetFallible();
	loader.RegisterFunction(function);
}

} // namespace pixdb
} // namespace duckdb
