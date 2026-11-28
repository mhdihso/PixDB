#include "pixdb/functions/ascii.hpp"

#include "duckdb/common/exception.hpp"
#include "duckdb/common/types/value.hpp"
#include "duckdb/function/scalar_function.hpp"
#include "duckdb/function/table_function.hpp"
#include "duckdb/main/client_context.hpp"
#include "duckdb/main/config.hpp"

#include <array>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <string>

#ifdef _WIN32
#include <windows.h>
#else
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

// POSIX exposes the current process environment through this system-owned variable.
extern char **environ; // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
#endif

namespace duckdb {
namespace pixdb {

namespace {

constexpr idx_t MAX_ASCII_OUTPUT_BYTES = 64ULL * 1024ULL * 1024ULL;

struct AsciiSettings {
	string converter_path;
	uint64_t width;
	uint64_t height;
	string custom_map;
	bool color;
	bool grayscale;
	bool negative;
	bool complex;
	bool braille;
	bool dither;
	uint64_t threshold;
	bool flip_x;
	bool flip_y;
};

struct AsciiLinesBindData : public TableFunctionData {
	AsciiLinesBindData(string image_path_p, AsciiSettings settings_p)
	    : image_path(std::move(image_path_p)), settings(std::move(settings_p)) {
	}

	string image_path;
	AsciiSettings settings;
};

struct AsciiLinesGlobalState : public GlobalTableFunctionState {
	vector<string> lines;
	idx_t offset = 0;

	idx_t MaxThreads() const override {
		return 1;
	}
};

Value GetSetting(ClientContext &context, const string &name) {
	Value value;
	if (!context.TryGetCurrentSetting(name, value)) {
		throw InternalException("PixDB setting '%s' is not registered", name);
	}
	return value;
}

AsciiSettings ReadSettings(ClientContext &context) {
	AsciiSettings settings;
	settings.converter_path = StringValue::Get(GetSetting(context, "pixdb_ascii_converter_path"));
	settings.width = GetSetting(context, "pixdb_ascii_width").GetValue<uint64_t>();
	settings.height = GetSetting(context, "pixdb_ascii_height").GetValue<uint64_t>();
	settings.custom_map = StringValue::Get(GetSetting(context, "pixdb_ascii_map"));
	settings.color = GetSetting(context, "pixdb_ascii_color").GetValue<bool>();
	settings.grayscale = GetSetting(context, "pixdb_ascii_grayscale").GetValue<bool>();
	settings.negative = GetSetting(context, "pixdb_ascii_negative").GetValue<bool>();
	settings.complex = GetSetting(context, "pixdb_ascii_complex").GetValue<bool>();
	settings.braille = GetSetting(context, "pixdb_ascii_braille").GetValue<bool>();
	settings.dither = GetSetting(context, "pixdb_ascii_dither").GetValue<bool>();
	settings.threshold = GetSetting(context, "pixdb_ascii_threshold").GetValue<uint64_t>();
	settings.flip_x = GetSetting(context, "pixdb_ascii_flip_x").GetValue<bool>();
	settings.flip_y = GetSetting(context, "pixdb_ascii_flip_y").GetValue<bool>();
	return settings;
}

void ValidateSettings(const AsciiSettings &settings) {
	if (settings.converter_path.empty()) {
		throw InvalidInputException("pixdb_ascii_converter_path cannot be empty");
	}
	if (settings.width == 0 || settings.width > 1000) {
		throw InvalidInputException("pixdb_ascii_width must be between 1 and 1000");
	}
	if (settings.height > 1000) {
		throw InvalidInputException("pixdb_ascii_height must be between 0 and 1000");
	}
	if (settings.threshold > 255) {
		throw InvalidInputException("pixdb_ascii_threshold must be between 0 and 255");
	}
	if (settings.custom_map.size() > 4096) {
		throw InvalidInputException("pixdb_ascii_map cannot exceed 4096 bytes");
	}
	if (settings.color && settings.grayscale) {
		throw InvalidInputException("pixdb_ascii_color and pixdb_ascii_grayscale cannot both be enabled");
	}
}

void AddFlag(vector<string> &arguments, const char *flag, bool enabled) {
	if (enabled) {
		arguments.emplace_back(flag);
	}
}

vector<string> BuildArguments(const string &image_path, const AsciiSettings &settings) {
	vector<string> arguments {settings.converter_path};

	if (settings.height == 0) {
		arguments.emplace_back("--width");
		arguments.push_back(std::to_string(settings.width));
	} else {
		arguments.emplace_back("--dimensions");
		arguments.push_back(std::to_string(settings.width) + "," + std::to_string(settings.height));
	}
	if (!settings.custom_map.empty()) {
		arguments.emplace_back("--map");
		arguments.push_back(settings.custom_map);
	}
	AddFlag(arguments, "--color", settings.color);
	AddFlag(arguments, "--grayscale", settings.grayscale);
	AddFlag(arguments, "--negative", settings.negative);
	AddFlag(arguments, "--complex", settings.complex);
	AddFlag(arguments, "--braille", settings.braille);
	AddFlag(arguments, "--dither", settings.dither);
	AddFlag(arguments, "--flipX", settings.flip_x);
	AddFlag(arguments, "--flipY", settings.flip_y);
	if (settings.braille) {
		arguments.emplace_back("--threshold");
		arguments.push_back(std::to_string(settings.threshold));
	}
	// Everything after "--" is positional, so a path beginning with "-" cannot be parsed as a converter option.
	arguments.emplace_back("--");
	arguments.push_back(image_path);
	return arguments;
}

#ifdef _WIN32
string QuoteWindowsArgument(const string &argument) {
	string result = "\"";
	idx_t backslashes = 0;
	for (const auto character : argument) {
		if (character == '\\') {
			backslashes++;
			continue;
		}
		if (character == '"') {
			result.append(backslashes * 2 + 1, '\\');
			result += '"';
		} else {
			result.append(backslashes, '\\');
			result += character;
		}
		backslashes = 0;
	}
	result.append(backslashes * 2, '\\');
	result += '"';
	return result;
}

string RunProcess(const vector<string> &arguments) {
	SECURITY_ATTRIBUTES security_attributes {};
	security_attributes.nLength = sizeof(SECURITY_ATTRIBUTES);
	security_attributes.bInheritHandle = TRUE;
	HANDLE read_handle = nullptr;
	HANDLE write_handle = nullptr;
	if (!CreatePipe(&read_handle, &write_handle, &security_attributes, 0)) {
		throw IOException("PixDB could not create a converter output pipe (%d)", GetLastError());
	}
	if (!SetHandleInformation(read_handle, HANDLE_FLAG_INHERIT, 0)) {
		auto error = GetLastError();
		CloseHandle(read_handle);
		CloseHandle(write_handle);
		throw IOException("PixDB could not configure the converter output pipe (%d)", error);
	}

	string command_line;
	for (const auto &argument : arguments) {
		if (!command_line.empty()) {
			command_line += ' ';
		}
		command_line += QuoteWindowsArgument(argument);
	}
	vector<char> mutable_command(command_line.begin(), command_line.end());
	mutable_command.push_back('\0');

	STARTUPINFOA startup_info {};
	startup_info.cb = sizeof(STARTUPINFOA);
	startup_info.dwFlags = STARTF_USESTDHANDLES;
	startup_info.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
	startup_info.hStdOutput = write_handle;
	startup_info.hStdError = write_handle;
	PROCESS_INFORMATION process_info {};
	if (!CreateProcessA(arguments[0].c_str(), mutable_command.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr,
	                    nullptr, &startup_info, &process_info)) {
		auto error = GetLastError();
		CloseHandle(read_handle);
		CloseHandle(write_handle);
		throw IOException("PixDB could not start ascii-image-converter (%d)", error);
	}
	CloseHandle(write_handle);

	string output;
	bool output_too_large = false;
	std::array<char, 4096> buffer;
	DWORD bytes_read = 0;
	while (ReadFile(read_handle, buffer.data(), static_cast<DWORD>(buffer.size()), &bytes_read, nullptr) &&
	       bytes_read > 0) {
		if (!output_too_large) {
			output.append(buffer.data(), bytes_read);
			output_too_large = output.size() > MAX_ASCII_OUTPUT_BYTES;
		}
	}
	CloseHandle(read_handle);
	WaitForSingleObject(process_info.hProcess, INFINITE);
	DWORD exit_code = 1;
	GetExitCodeProcess(process_info.hProcess, &exit_code);
	CloseHandle(process_info.hThread);
	CloseHandle(process_info.hProcess);
	if (output_too_large) {
		throw InvalidInputException("ascii-image-converter output exceeded 64 MiB");
	}
	if (exit_code != 0) {
		throw IOException("ascii-image-converter failed with exit code %d: %s", exit_code, output);
	}
	return output;
}
#else
string RunProcess(vector<string> &arguments) {
	int pipe_handles[2];
	if (pipe(pipe_handles) != 0) {
		throw IOException("PixDB could not create a converter output pipe: %s", strerror(errno));
	}

	posix_spawn_file_actions_t actions;
	auto action_status = posix_spawn_file_actions_init(&actions);
	auto actions_initialized = action_status == 0;
	if (action_status == 0) {
		action_status = posix_spawn_file_actions_adddup2(&actions, pipe_handles[1], STDOUT_FILENO);
	}
	if (action_status == 0) {
		action_status = posix_spawn_file_actions_adddup2(&actions, pipe_handles[1], STDERR_FILENO);
	}
	if (action_status == 0) {
		action_status = posix_spawn_file_actions_addclose(&actions, pipe_handles[0]);
	}
	if (action_status == 0) {
		action_status = posix_spawn_file_actions_addclose(&actions, pipe_handles[1]);
	}
	if (action_status != 0) {
		if (actions_initialized) {
			posix_spawn_file_actions_destroy(&actions);
		}
		close(pipe_handles[0]);
		close(pipe_handles[1]);
		throw IOException("PixDB could not configure the converter process: %s", strerror(action_status));
	}

	vector<char *> argument_pointers;
	argument_pointers.reserve(arguments.size() + 1);
	for (auto &argument : arguments) {
		argument_pointers.push_back(&argument[0]);
	}
	argument_pointers.push_back(nullptr);

	pid_t process_id;
	auto spawn_status =
	    posix_spawnp(&process_id, arguments[0].c_str(), &actions, nullptr, argument_pointers.data(), environ);
	posix_spawn_file_actions_destroy(&actions);
	close(pipe_handles[1]);
	if (spawn_status != 0) {
		close(pipe_handles[0]);
		throw IOException("PixDB could not start ascii-image-converter: %s", strerror(spawn_status));
	}

	string output;
	bool output_too_large = false;
	std::array<char, 4096> buffer;
	ssize_t bytes_read;
	int read_error = 0;
	do {
		bytes_read = read(pipe_handles[0], buffer.data(), buffer.size());
		if (bytes_read < 0 && errno == EINTR) {
			continue;
		}
		if (bytes_read <= 0) {
			if (bytes_read < 0) {
				read_error = errno;
			}
			break;
		}
		if (!output_too_large) {
			output.append(buffer.data(), static_cast<idx_t>(bytes_read));
			output_too_large = output.size() > MAX_ASCII_OUTPUT_BYTES;
		}
	} while (true);
	close(pipe_handles[0]);

	int status = 0;
	pid_t wait_result;
	do {
		wait_result = waitpid(process_id, &status, 0);
	} while (wait_result < 0 && errno == EINTR);
	if (wait_result < 0) {
		throw IOException("PixDB could not wait for ascii-image-converter: %s", strerror(errno));
	}
	if (read_error != 0) {
		throw IOException("PixDB could not read ascii-image-converter output: %s", strerror(read_error));
	}
	if (output_too_large) {
		throw InvalidInputException("ascii-image-converter output exceeded 64 MiB");
	}
	if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
		auto exit_code = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
		throw IOException("ascii-image-converter failed with exit code %d: %s", exit_code, output);
	}
	return output;
}
#endif

string RunConverter(const string &image_path, const AsciiSettings &settings) {
	if (image_path.empty()) {
		throw InvalidInputException("pixdb_ascii image path cannot be empty");
	}
	ValidateSettings(settings);
	auto arguments = BuildArguments(image_path, settings);
	return RunProcess(arguments);
}

vector<string> SplitAsciiLines(const string &output) {
	vector<string> lines;
	idx_t start = 0;
	while (start < output.size()) {
		auto end = output.find('\n', start);
		if (end == string::npos) {
			lines.push_back(output.substr(start));
			break;
		}
		auto length = end - start;
		if (length > 0 && output[end - 1] == '\r') {
			length--;
		}
		lines.push_back(output.substr(start, length));
		start = end + 1;
	}
	return lines;
}

void PixdbAsciiScalarFunction(DataChunk &args, ExpressionState &state, Vector &result) {
	auto settings = ReadSettings(state.GetContext());
	auto &path_vector = args.data[0];
	UnaryExecutor::Execute<string_t, string_t>(path_vector, result, args.size(), [&](string_t path) {
		auto output = RunConverter(path.GetString(), settings);
		return StringVector::AddString(result, output);
	});
}

unique_ptr<FunctionData> PixdbAsciiLinesBind(ClientContext &context, TableFunctionBindInput &input,
                                             vector<LogicalType> &return_types, vector<string> &names) {
	if (input.inputs[0].IsNull()) {
		throw InvalidInputException("pixdb_ascii_lines image path cannot be NULL");
	}
	auto image_path = StringValue::Get(input.inputs[0]);
	if (image_path.empty()) {
		throw InvalidInputException("pixdb_ascii_lines image path cannot be empty");
	}
	auto settings = ReadSettings(context);
	ValidateSettings(settings);
	return_types.emplace_back(LogicalType::VARCHAR);
	names.emplace_back("ascii_line");
	return make_uniq<AsciiLinesBindData>(std::move(image_path), std::move(settings));
}

unique_ptr<GlobalTableFunctionState> PixdbAsciiLinesInit(ClientContext &, TableFunctionInitInput &input) {
	auto &bind_data = input.bind_data->Cast<AsciiLinesBindData>();
	auto result = make_uniq<AsciiLinesGlobalState>();
	result->lines = SplitAsciiLines(RunConverter(bind_data.image_path, bind_data.settings));
	return std::move(result);
}

void PixdbAsciiLinesFunction(ClientContext &, TableFunctionInput &input, DataChunk &output) {
	auto &state = input.global_state->Cast<AsciiLinesGlobalState>();
	idx_t count = 0;
	while (state.offset < state.lines.size() && count < STANDARD_VECTOR_SIZE) {
		output.SetValue(0, count, Value(state.lines[state.offset]));
		state.offset++;
		count++;
	}
	output.SetCardinality(count);
}

void RegisterAsciiSettings(ExtensionLoader &loader) {
	auto &config = DBConfig::GetConfig(loader.GetDatabaseInstance());
	config.AddExtensionOption("pixdb_ascii_converter_path", "Path to the ascii-image-converter executable",
	                          LogicalType::VARCHAR, Value("ascii-image-converter"));
	config.AddExtensionOption("pixdb_ascii_width", "ASCII output width in characters", LogicalType::UBIGINT,
	                          Value::UBIGINT(80));
	config.AddExtensionOption("pixdb_ascii_height", "ASCII output height; zero preserves aspect ratio",
	                          LogicalType::UBIGINT, Value::UBIGINT(0));
	config.AddExtensionOption("pixdb_ascii_map", "Custom character map ordered darkest to lightest",
	                          LogicalType::VARCHAR, Value(""));
	config.AddExtensionOption("pixdb_ascii_color", "Emit ANSI-colored ASCII output", LogicalType::BOOLEAN,
	                          Value(false));
	config.AddExtensionOption("pixdb_ascii_grayscale", "Emit ANSI grayscale ASCII output", LogicalType::BOOLEAN,
	                          Value(false));
	config.AddExtensionOption("pixdb_ascii_negative", "Invert image lighting", LogicalType::BOOLEAN, Value(false));
	config.AddExtensionOption("pixdb_ascii_complex", "Use the converter's detailed character map", LogicalType::BOOLEAN,
	                          Value(false));
	config.AddExtensionOption("pixdb_ascii_braille", "Render with Unicode braille characters", LogicalType::BOOLEAN,
	                          Value(false));
	config.AddExtensionOption("pixdb_ascii_dither", "Apply dithering to braille output", LogicalType::BOOLEAN,
	                          Value(false));
	config.AddExtensionOption("pixdb_ascii_threshold", "Braille threshold from zero to 255", LogicalType::UBIGINT,
	                          Value::UBIGINT(128));
	config.AddExtensionOption("pixdb_ascii_flip_x", "Flip ASCII output horizontally", LogicalType::BOOLEAN,
	                          Value(false));
	config.AddExtensionOption("pixdb_ascii_flip_y", "Flip ASCII output vertically", LogicalType::BOOLEAN, Value(false));
}

} // namespace

void RegisterAsciiFunction(ExtensionLoader &loader) {
	RegisterAsciiSettings(loader);
	auto function =
	    ScalarFunction("pixdb_ascii", {LogicalType::VARCHAR}, LogicalType::VARCHAR, PixdbAsciiScalarFunction);
	function.SetVolatile();
	function.SetFallible();
	loader.RegisterFunction(function);

	auto lines_function = TableFunction("pixdb_ascii_lines", {LogicalType::VARCHAR}, PixdbAsciiLinesFunction,
	                                    PixdbAsciiLinesBind, PixdbAsciiLinesInit);
	loader.RegisterFunction(lines_function);
}

} // namespace pixdb
} // namespace duckdb
