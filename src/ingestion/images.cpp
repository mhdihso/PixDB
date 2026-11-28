#include "pixdb/ingestion/images.hpp"

#include "pixdb/image/metadata.hpp"

#include "duckdb/common/algorithm.hpp"
#include "duckdb/common/error_data.hpp"
#include "duckdb/common/exception.hpp"
#include "duckdb/common/file_system.hpp"
#include "duckdb/common/types/value.hpp"
#include "duckdb/function/table_function.hpp"
#include "duckdb/main/client_context.hpp"

namespace duckdb {
namespace pixdb {

namespace {

enum ImageColumn : column_t {
	IMAGE_COLUMN_FILENAME = 0,
	IMAGE_COLUMN_FORMAT = 1,
	IMAGE_COLUMN_WIDTH = 2,
	IMAGE_COLUMN_HEIGHT = 3,
	IMAGE_COLUMN_CHANNELS = 4,
	IMAGE_COLUMN_HAS_ALPHA = 5,
	IMAGE_COLUMN_SIZE = 6,
	IMAGE_COLUMN_LAST_MODIFIED = 7
};

struct ImagesBindData : public TableFunctionData {
	vector<OpenFileInfo> files;
	bool ignore_errors = false;
	bool source_has_glob = false;
};

struct ImagesGlobalState : public GlobalTableFunctionState {
	vector<ColumnIndex> column_ids;
	idx_t file_offset = 0;

	idx_t MaxThreads() const override {
		return 1;
	}
};

bool HasSupportedImageExtension(const string &path) {
	auto dot = path.find_last_of('.');
	if (dot == string::npos) {
		return false;
	}
	auto extension = StringUtil::Lower(path.substr(dot + 1));
	return extension == "jpg" || extension == "jpeg" || extension == "png" || extension == "gif" || extension == "bmp";
}

bool CanIgnoreError(const ErrorData &error) {
	switch (error.Type()) {
	case ExceptionType::IO:
	case ExceptionType::INVALID_INPUT:
	case ExceptionType::PERMISSION:
		return true;
	default:
		return false;
	}
}

unique_ptr<FunctionData> ImagesBind(ClientContext &context, TableFunctionBindInput &input,
                                    vector<LogicalType> &return_types, vector<string> &names) {
	if (input.inputs[0].IsNull()) {
		throw BinderException("pixdb_images source cannot be NULL");
	}
	auto source = StringValue::Get(input.inputs[0]);
	if (source.empty()) {
		throw BinderException("pixdb_images source cannot be empty");
	}
	if (FileSystem::IsRemoteFile(source)) {
		throw NotImplementedException("pixdb_images currently supports local files only");
	}

	auto result = make_uniq<ImagesBindData>();
	result->source_has_glob = FileSystem::HasGlob(source);
	auto ignore_entry = input.named_parameters.find("ignore_errors");
	if (ignore_entry != input.named_parameters.end()) {
		if (ignore_entry->second.IsNull()) {
			throw BinderException("pixdb_images ignore_errors cannot be NULL");
		}
		result->ignore_errors = BooleanValue::Get(ignore_entry->second);
	}

	auto &fs = FileSystem::GetFileSystem(context);
	// A directory source scans every file below it.
	if (!result->source_has_glob && fs.DirectoryExists(source)) {
		auto directory = source;
		while (directory.size() > 1 && (directory.back() == '/' || directory.back() == '\\')) {
			directory.pop_back();
		}
		result->source_has_glob = true;
		result->files = fs.Glob(fs.JoinPath(directory, "**"));
	} else {
		result->files = fs.Glob(source);
	}
	if (result->files.empty() && !result->source_has_glob) {
		throw IOException("pixdb_images file does not exist: '%s'", source);
	}
	// Directories can match a glob (for example a folder named "album.png"); they are not images.
	result->files.erase(std::remove_if(result->files.begin(), result->files.end(),
	                                   [&](const OpenFileInfo &file) { return fs.DirectoryExists(file.path); }),
	                    result->files.end());
	for (const auto &file : result->files) {
		if (FileSystem::IsRemoteFile(file.path)) {
			throw NotImplementedException("pixdb_images currently supports local files only: '%s'", file.path);
		}
	}
	sort(result->files.begin(), result->files.end());

	names.emplace_back("filename");
	return_types.emplace_back(LogicalType::VARCHAR);
	names.emplace_back("format");
	return_types.emplace_back(LogicalType::VARCHAR);
	names.emplace_back("width");
	return_types.emplace_back(LogicalType::UINTEGER);
	names.emplace_back("height");
	return_types.emplace_back(LogicalType::UINTEGER);
	names.emplace_back("channels");
	return_types.emplace_back(LogicalType::UTINYINT);
	names.emplace_back("has_alpha");
	return_types.emplace_back(LogicalType::BOOLEAN);
	names.emplace_back("size");
	return_types.emplace_back(LogicalType::UBIGINT);
	names.emplace_back("last_modified");
	return_types.emplace_back(LogicalType::TIMESTAMP);
	return std::move(result);
}

unique_ptr<GlobalTableFunctionState> ImagesInit(ClientContext &, TableFunctionInitInput &input) {
	auto result = make_uniq<ImagesGlobalState>();
	result->column_ids = input.column_indexes;
	return std::move(result);
}

void WriteImageRow(ClientContext &context, const ImagesGlobalState &state, const OpenFileInfo &file, idx_t output_row,
                   DataChunk &output) {
	auto &fs = FileSystem::GetFileSystem(context);
	auto handle = fs.OpenFile(file, FileFlags::FILE_FLAGS_READ);
	auto format = DetectImageFormat(*handle);
	if (format.empty()) {
		throw InvalidInputException("unsupported image format; expected JPEG, PNG, GIF, or BMP");
	}
	auto metadata = ReadImageMetadata(*handle, std::move(format));

	for (idx_t output_column = 0; output_column < state.column_ids.size(); output_column++) {
		auto column_id = state.column_ids[output_column].GetPrimaryIndex();
		if (column_id == COLUMN_IDENTIFIER_ROW_ID) {
			continue;
		}
		switch (column_id) {
		case IMAGE_COLUMN_FILENAME:
			output.SetValue(output_column, output_row, Value(file.path));
			break;
		case IMAGE_COLUMN_FORMAT:
			output.SetValue(output_column, output_row, Value(metadata.format));
			break;
		case IMAGE_COLUMN_WIDTH:
			output.SetValue(output_column, output_row, Value::UINTEGER(metadata.width));
			break;
		case IMAGE_COLUMN_HEIGHT:
			output.SetValue(output_column, output_row, Value::UINTEGER(metadata.height));
			break;
		case IMAGE_COLUMN_CHANNELS:
			output.SetValue(output_column, output_row, Value::UTINYINT(metadata.channels));
			break;
		case IMAGE_COLUMN_HAS_ALPHA:
			output.SetValue(output_column, output_row, Value::BOOLEAN(metadata.has_alpha));
			break;
		case IMAGE_COLUMN_SIZE:
			output.SetValue(output_column, output_row, Value::UBIGINT(handle->GetFileSize()));
			break;
		case IMAGE_COLUMN_LAST_MODIFIED: {
			try {
				output.SetValue(output_column, output_row, Value::TIMESTAMP(fs.GetLastModifiedTime(*handle)));
			} catch (std::exception &exception) {
				ErrorData error(exception);
				if (error.Type() == ExceptionType::NOT_IMPLEMENTED || error.Type() == ExceptionType::CONVERSION) {
					FlatVector::SetNull(output.data[output_column], output_row, true);
				} else {
					throw;
				}
			}
			break;
		}
		default:
			throw InternalException("Unsupported pixdb_images column index");
		}
	}
}

void ImagesFunction(ClientContext &context, TableFunctionInput &input, DataChunk &output) {
	auto &bind_data = input.bind_data->Cast<ImagesBindData>();
	auto &state = input.global_state->Cast<ImagesGlobalState>();
	idx_t output_count = 0;

	while (state.file_offset < bind_data.files.size() && output_count < STANDARD_VECTOR_SIZE) {
		auto &file = bind_data.files[state.file_offset++];
		try {
			WriteImageRow(context, state, file, output_count, output);
			output_count++;
		} catch (std::exception &exception) {
			ErrorData error(exception);
			if (!CanIgnoreError(error)) {
				throw;
			}
			if (bind_data.ignore_errors || (bind_data.source_has_glob && !HasSupportedImageExtension(file.path))) {
				continue;
			}
			throw InvalidInputException("pixdb_images failed for '%s': %s", file.path, error.RawMessage());
		}
	}
	output.SetCardinality(output_count);
}

} // namespace

void RegisterImagesFunction(ExtensionLoader &loader) {
	auto function = TableFunction("pixdb_images", {LogicalType::VARCHAR}, ImagesFunction, ImagesBind, ImagesInit);
	function.named_parameters["ignore_errors"] = LogicalType::BOOLEAN;
	function.projection_pushdown = true;
	loader.RegisterFunction(function);
}

} // namespace pixdb
} // namespace duckdb
