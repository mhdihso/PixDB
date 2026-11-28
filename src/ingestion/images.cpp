#include "pixdb/ingestion/images.hpp"

#include "pixdb/image/metadata.hpp"

#include "duckdb/common/algorithm.hpp"
#include "duckdb/common/set.hpp"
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
	IMAGE_COLUMN_LAST_MODIFIED = 7,
	IMAGE_COLUMN_ORIENTATION = 8
};

struct ImagesBindData : public TableFunctionData {
	vector<string> sources;
	bool ignore_errors = false;
};

struct ImagesGlobalState : public GlobalTableFunctionState {
	vector<ColumnIndex> column_ids;
	vector<OpenFileInfo> files;
	// Whether each file was selected by a glob or directory scan, so stray non-images can be skipped silently.
	vector<bool> file_from_glob;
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

vector<string> ReadSources(const Value &input) {
	if (input.IsNull()) {
		throw BinderException("pixdb_images source cannot be NULL");
	}
	vector<string> sources;
	if (input.type().id() == LogicalTypeId::LIST) {
		for (const auto &child : ListValue::GetChildren(input)) {
			if (child.IsNull()) {
				throw BinderException("pixdb_images source list cannot contain NULL");
			}
			sources.push_back(StringValue::Get(child));
		}
		if (sources.empty()) {
			throw BinderException("pixdb_images source list cannot be empty");
		}
	} else {
		sources.push_back(StringValue::Get(input));
	}
	for (const auto &source : sources) {
		if (source.empty()) {
			throw BinderException("pixdb_images source cannot be empty");
		}
		if (FileSystem::IsRemoteFile(source)) {
			throw NotImplementedException("pixdb_images currently supports local files only");
		}
	}
	return sources;
}

// Expands sources at execution time, so prepared statements and re-run queries see the current files.
void ResolveSources(ClientContext &context, const vector<string> &sources, vector<OpenFileInfo> &files,
                    vector<bool> &file_from_glob) {
	auto &fs = FileSystem::GetFileSystem(context);
	for (const auto &source : sources) {
		auto source_has_glob = FileSystem::HasGlob(source);
		vector<OpenFileInfo> matches;
		// A directory source scans every file below it.
		if (!source_has_glob && fs.DirectoryExists(source)) {
			auto directory = source;
			while (directory.size() > 1 && (directory.back() == '/' || directory.back() == '\\')) {
				directory.pop_back();
			}
			source_has_glob = true;
			matches = fs.Glob(fs.JoinPath(directory, "**"));
		} else {
			matches = fs.Glob(source);
		}
		if (matches.empty() && !source_has_glob) {
			throw IOException("pixdb_images file does not exist: '%s'", source);
		}
		for (auto &match : matches) {
			if (FileSystem::IsRemoteFile(match.path)) {
				throw NotImplementedException("pixdb_images currently supports local files only: '%s'", match.path);
			}
			// Directories can match a glob (for example a folder named "album.png"); they are not images.
			if (fs.DirectoryExists(match.path)) {
				continue;
			}
			files.push_back(std::move(match));
			file_from_glob.push_back(source_has_glob);
		}
	}
	// Sort files together with their glob flag so ordering stays deterministic.
	vector<idx_t> order(files.size());
	for (idx_t index = 0; index < order.size(); index++) {
		order[index] = index;
	}
	sort(order.begin(), order.end(), [&](idx_t left, idx_t right) { return files[left].path < files[right].path; });
	vector<OpenFileInfo> sorted_files;
	vector<bool> sorted_flags;
	set<string> seen;
	for (auto index : order) {
		if (!seen.insert(files[index].path).second) {
			continue; // the same file selected by two sources appears once
		}
		sorted_files.push_back(std::move(files[index]));
		sorted_flags.push_back(file_from_glob[index]);
	}
	files = std::move(sorted_files);
	file_from_glob = std::move(sorted_flags);
}

unique_ptr<FunctionData> ImagesBind(ClientContext &context, TableFunctionBindInput &input,
                                    vector<LogicalType> &return_types, vector<string> &names) {
	auto sources = ReadSources(input.inputs[0]);

	auto result = make_uniq<ImagesBindData>();
	auto ignore_entry = input.named_parameters.find("ignore_errors");
	if (ignore_entry != input.named_parameters.end()) {
		if (ignore_entry->second.IsNull()) {
			throw BinderException("pixdb_images ignore_errors cannot be NULL");
		}
		result->ignore_errors = BooleanValue::Get(ignore_entry->second);
	}

	result->sources = std::move(sources);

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
	names.emplace_back("orientation");
	return_types.emplace_back(LogicalType::UTINYINT);
	return std::move(result);
}

unique_ptr<GlobalTableFunctionState> ImagesInit(ClientContext &context, TableFunctionInitInput &input) {
	auto &bind_data = input.bind_data->Cast<ImagesBindData>();
	auto result = make_uniq<ImagesGlobalState>();
	result->column_ids = input.column_indexes;
	ResolveSources(context, bind_data.sources, result->files, result->file_from_glob);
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
		auto &column_vector = output.data[output_column];
		switch (column_id) {
		case IMAGE_COLUMN_FILENAME:
			FlatVector::GetData<string_t>(column_vector)[output_row] =
			    StringVector::AddString(column_vector, file.path);
			break;
		case IMAGE_COLUMN_FORMAT:
			FlatVector::GetData<string_t>(column_vector)[output_row] =
			    StringVector::AddString(column_vector, metadata.format);
			break;
		case IMAGE_COLUMN_WIDTH:
			FlatVector::GetData<uint32_t>(column_vector)[output_row] = metadata.width;
			break;
		case IMAGE_COLUMN_HEIGHT:
			FlatVector::GetData<uint32_t>(column_vector)[output_row] = metadata.height;
			break;
		case IMAGE_COLUMN_CHANNELS:
			FlatVector::GetData<uint8_t>(column_vector)[output_row] = metadata.channels;
			break;
		case IMAGE_COLUMN_HAS_ALPHA:
			FlatVector::GetData<bool>(column_vector)[output_row] = metadata.has_alpha;
			break;
		case IMAGE_COLUMN_SIZE:
			FlatVector::GetData<uint64_t>(column_vector)[output_row] = handle->GetFileSize();
			break;
		case IMAGE_COLUMN_LAST_MODIFIED: {
			try {
				FlatVector::GetData<timestamp_t>(column_vector)[output_row] = fs.GetLastModifiedTime(*handle);
			} catch (std::exception &exception) {
				ErrorData error(exception);
				if (error.Type() == ExceptionType::NOT_IMPLEMENTED || error.Type() == ExceptionType::CONVERSION) {
					FlatVector::SetNull(column_vector, output_row, true);
				} else {
					throw;
				}
			}
			break;
		}
		case IMAGE_COLUMN_ORIENTATION:
			if (metadata.orientation == 0) {
				FlatVector::SetNull(column_vector, output_row, true);
			} else {
				FlatVector::GetData<uint8_t>(column_vector)[output_row] = metadata.orientation;
			}
			break;
		default:
			throw InternalException("Unsupported pixdb_images column index");
		}
	}
}

void ImagesFunction(ClientContext &context, TableFunctionInput &input, DataChunk &output) {
	auto &bind_data = input.bind_data->Cast<ImagesBindData>();
	auto &state = input.global_state->Cast<ImagesGlobalState>();
	idx_t output_count = 0;

	while (state.file_offset < state.files.size() && output_count < STANDARD_VECTOR_SIZE) {
		auto file_index = state.file_offset++;
		auto &file = state.files[file_index];
		try {
			WriteImageRow(context, state, file, output_count, output);
			output_count++;
		} catch (std::exception &exception) {
			ErrorData error(exception);
			if (!CanIgnoreError(error)) {
				throw;
			}
			if (bind_data.ignore_errors ||
			    (state.file_from_glob[file_index] && !HasSupportedImageExtension(file.path))) {
				continue;
			}
			throw InvalidInputException("pixdb_images failed for '%s': %s", file.path, error.RawMessage());
		}
	}
	output.SetCardinality(output_count);
}

} // namespace

void RegisterImagesFunction(ExtensionLoader &loader) {
	TableFunctionSet set("pixdb_images");
	for (const auto &source_type :
	     vector<LogicalType> {LogicalType::VARCHAR, LogicalType::LIST(LogicalType::VARCHAR)}) {
		TableFunction function("pixdb_images", {source_type}, ImagesFunction, ImagesBind, ImagesInit);
		function.named_parameters["ignore_errors"] = LogicalType::BOOLEAN;
		function.projection_pushdown = true;
		set.AddFunction(function);
	}
	loader.RegisterFunction(set);
}

} // namespace pixdb
} // namespace duckdb
