#include "pixdb/functions/ascii.hpp"

#include "pixdb/image/ascii_render.hpp"
#include "pixdb/image/metadata.hpp"

#include "duckdb/common/exception.hpp"
#include "duckdb/common/file_system.hpp"
#include "duckdb/common/string_util.hpp"
#include "duckdb/common/types/value.hpp"
#include "duckdb/function/scalar_function.hpp"
#include "duckdb/function/table_function.hpp"
#include "duckdb/main/client_context.hpp"
#include "duckdb/main/config.hpp"
#include "duckdb/main/settings.hpp"

#include <array>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <string>

#ifdef _WIN32
#include "duckdb/common/windows_util.hpp"

#include <windows.h>
#else
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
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
	string renderer;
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
	uint64_t timeout_ms;
	bool allow_urls;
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

void ValidateSettings(const AsciiSettings &settings);

AsciiSettings ReadSettings(ClientContext &context) {
	AsciiSettings settings;
	settings.renderer = StringValue::Get(GetSetting(context, "pixdb_ascii_renderer"));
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
	settings.timeout_ms = GetSetting(context, "pixdb_ascii_timeout_ms").GetValue<uint64_t>();
	settings.allow_urls = GetSetting(context, "pixdb_ascii_allow_urls").GetValue<bool>();
	settings.flip_x = GetSetting(context, "pixdb_ascii_flip_x").GetValue<bool>();
	settings.flip_y = GetSetting(context, "pixdb_ascii_flip_y").GetValue<bool>();
	ValidateSettings(settings);
	return settings;
}

void ValidateSettings(const AsciiSettings &settings) {
	if (settings.renderer != "native" && settings.renderer != "converter") {
		throw InvalidInputException("pixdb_ascii_renderer must be 'native' or 'converter'");
	}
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

using ProcessClock = std::chrono::steady_clock;

struct ProcessDeadline {
	explicit ProcessDeadline(uint64_t timeout_ms)
	    : enabled(timeout_ms > 0), deadline(ProcessClock::now() + std::chrono::milliseconds(timeout_ms)) {
	}

	bool Expired() const {
		return enabled && ProcessClock::now() >= deadline;
	}

	bool enabled;
	ProcessClock::time_point deadline;
};

constexpr int PROCESS_POLL_INTERVAL_MS = 50;

string FailureDetail(const string &standard_output, const string &standard_error) {
	return standard_error.empty() ? standard_output : standard_error;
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

struct WindowsHandle {
	explicit WindowsHandle(HANDLE handle_p) : handle(handle_p) {
	}
	~WindowsHandle() {
		if (handle != INVALID_HANDLE_VALUE && handle != nullptr) {
			CloseHandle(handle);
		}
	}
	WindowsHandle(const WindowsHandle &) = delete;
	WindowsHandle &operator=(const WindowsHandle &) = delete;

	HANDLE handle;
};

struct WindowsPipe {
	HANDLE read_handle = nullptr;
	HANDLE write_handle = nullptr;

	~WindowsPipe() {
		if (read_handle) {
			CloseHandle(read_handle);
		}
		if (write_handle) {
			CloseHandle(write_handle);
		}
	}

	void CloseWrite() {
		if (write_handle) {
			CloseHandle(write_handle);
			write_handle = nullptr;
		}
	}
};

void CreateWindowsPipe(WindowsPipe &pipe) {
	SECURITY_ATTRIBUTES security_attributes {};
	security_attributes.nLength = sizeof(SECURITY_ATTRIBUTES);
	security_attributes.bInheritHandle = TRUE;
	if (!CreatePipe(&pipe.read_handle, &pipe.write_handle, &security_attributes, 0)) {
		throw IOException("PixDB could not create a converter output pipe (%d)", GetLastError());
	}
	if (!SetHandleInformation(pipe.read_handle, HANDLE_FLAG_INHERIT, 0)) {
		throw IOException("PixDB could not configure the converter output pipe (%d)", GetLastError());
	}
}

// Drains whatever is currently available without blocking. Returns false once the pipe is closed.
bool DrainWindowsPipe(HANDLE handle, string &output, bool &too_large) {
	std::array<char, 4096> buffer;
	while (true) {
		DWORD available = 0;
		if (!PeekNamedPipe(handle, nullptr, 0, nullptr, &available, nullptr)) {
			return false;
		}
		if (available == 0) {
			return true;
		}
		DWORD bytes_read = 0;
		if (!ReadFile(handle, buffer.data(), static_cast<DWORD>(buffer.size()), &bytes_read, nullptr) ||
		    bytes_read == 0) {
			return false;
		}
		if (!too_large) {
			output.append(buffer.data(), bytes_read);
			too_large = output.size() > MAX_ASCII_OUTPUT_BYTES;
		}
	}
}

string RunProcess(ClientContext &context, const vector<string> &arguments, uint64_t timeout_ms) {
	WindowsPipe standard_output;
	WindowsPipe standard_error;
	CreateWindowsPipe(standard_output);
	CreateWindowsPipe(standard_error);

	string command_line;
	for (const auto &argument : arguments) {
		if (!command_line.empty()) {
			command_line += ' ';
		}
		command_line += QuoteWindowsArgument(argument);
	}
	// Use the wide API so UTF-8 paths survive, and pass no application name so that Windows searches PATH
	// (and appends .exe) for the converter.
	auto wide_command = WindowsUtil::UTF8ToUnicode(command_line.c_str());
	vector<wchar_t> mutable_command(wide_command.begin(), wide_command.end());
	mutable_command.push_back(L'\0');

	// The converter has no use for the host's stdin.
	SECURITY_ATTRIBUTES inheritable {};
	inheritable.nLength = sizeof(SECURITY_ATTRIBUTES);
	inheritable.bInheritHandle = TRUE;
	WindowsHandle null_input(CreateFileA("NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &inheritable,
	                                     OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));

	STARTUPINFOW startup_info {};
	startup_info.cb = sizeof(STARTUPINFOW);
	startup_info.dwFlags = STARTF_USESTDHANDLES;
	startup_info.hStdInput = null_input.handle;
	startup_info.hStdOutput = standard_output.write_handle;
	startup_info.hStdError = standard_error.write_handle;
	PROCESS_INFORMATION process_info {};
	if (!CreateProcessW(nullptr, mutable_command.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr,
	                    &startup_info, &process_info)) {
		throw IOException("PixDB could not start ascii-image-converter (%d)", GetLastError());
	}
	standard_output.CloseWrite();
	standard_error.CloseWrite();

	string output;
	string error_output;
	bool output_too_large = false;
	bool error_too_large = false;
	bool timed_out = false;
	bool interrupted = false;
	ProcessDeadline deadline(timeout_ms);
	while (true) {
		auto output_open = DrainWindowsPipe(standard_output.read_handle, output, output_too_large);
		auto error_open = DrainWindowsPipe(standard_error.read_handle, error_output, error_too_large);
		if (!output_open && !error_open) {
			break;
		}
		if (output_too_large) {
			break;
		}
		if (context.IsInterrupted()) {
			interrupted = true;
			break;
		}
		if (deadline.Expired()) {
			timed_out = true;
			break;
		}
		Sleep(PROCESS_POLL_INTERVAL_MS);
	}
	if (timed_out || interrupted || output_too_large) {
		TerminateProcess(process_info.hProcess, 1);
	}
	WaitForSingleObject(process_info.hProcess, INFINITE);
	DWORD exit_code = 1;
	GetExitCodeProcess(process_info.hProcess, &exit_code);
	CloseHandle(process_info.hThread);
	CloseHandle(process_info.hProcess);
	if (interrupted) {
		throw InterruptException();
	}
	if (timed_out) {
		throw IOException("ascii-image-converter timed out after %s ms (see pixdb_ascii_timeout_ms)",
		                  std::to_string(timeout_ms));
	}
	if (output_too_large) {
		throw InvalidInputException("ascii-image-converter output exceeded 64 MiB");
	}
	if (exit_code != 0) {
		throw IOException("ascii-image-converter failed with exit code %d: %s", exit_code,
		                  FailureDetail(output, error_output));
	}
	return output;
}
#else
struct PosixPipe {
	int read_fd = -1;
	int write_fd = -1;

	~PosixPipe() {
		CloseRead();
		CloseWrite();
	}

	void CloseRead() {
		if (read_fd >= 0) {
			close(read_fd);
			read_fd = -1;
		}
	}

	void CloseWrite() {
		if (write_fd >= 0) {
			close(write_fd);
			write_fd = -1;
		}
	}
};

void CreatePosixPipe(PosixPipe &pipe_pair) {
	int handles[2];
	if (pipe(handles) != 0) {
		throw IOException("PixDB could not create a converter output pipe: %s", strerror(errno));
	}
	pipe_pair.read_fd = handles[0];
	pipe_pair.write_fd = handles[1];
	// Keep the descriptors out of unrelated child processes. dup2 into stdout/stderr clears the flag in the child.
	fcntl(handles[0], F_SETFD, FD_CLOEXEC);
	fcntl(handles[1], F_SETFD, FD_CLOEXEC);
}

// Reads one chunk from a pipe. Returns false at end of file or on error.
bool ReadPipeChunk(int fd, string &output, bool &too_large, int &read_error) {
	std::array<char, 4096> buffer;
	ssize_t bytes_read;
	do {
		bytes_read = read(fd, buffer.data(), buffer.size());
	} while (bytes_read < 0 && errno == EINTR);
	if (bytes_read < 0) {
		read_error = errno;
		return false;
	}
	if (bytes_read == 0) {
		return false;
	}
	if (!too_large) {
		output.append(buffer.data(), static_cast<idx_t>(bytes_read));
		too_large = output.size() > MAX_ASCII_OUTPUT_BYTES;
	}
	return true;
}

string RunProcess(ClientContext &context, vector<string> &arguments, uint64_t timeout_ms) {
	PosixPipe standard_output;
	PosixPipe standard_error;
	CreatePosixPipe(standard_output);
	CreatePosixPipe(standard_error);

	posix_spawn_file_actions_t actions;
	auto action_status = posix_spawn_file_actions_init(&actions);
	auto actions_initialized = action_status == 0;
	if (action_status == 0) {
		action_status = posix_spawn_file_actions_adddup2(&actions, standard_output.write_fd, STDOUT_FILENO);
	}
	if (action_status == 0) {
		action_status = posix_spawn_file_actions_adddup2(&actions, standard_error.write_fd, STDERR_FILENO);
	}
	if (action_status != 0) {
		if (actions_initialized) {
			posix_spawn_file_actions_destroy(&actions);
		}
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
	if (spawn_status != 0) {
		throw IOException("PixDB could not start ascii-image-converter: %s", strerror(spawn_status));
	}
	standard_output.CloseWrite();
	standard_error.CloseWrite();

	string output;
	string error_output;
	bool output_too_large = false;
	bool error_too_large = false;
	bool timed_out = false;
	bool interrupted = false;
	int read_error = 0;
	ProcessDeadline deadline(timeout_ms);
	while (standard_output.read_fd >= 0 || standard_error.read_fd >= 0) {
		if (context.IsInterrupted()) {
			interrupted = true;
			break;
		}
		if (deadline.Expired()) {
			timed_out = true;
			break;
		}
		struct pollfd poll_fds[2];
		nfds_t poll_count = 0;
		int output_slot = -1;
		int error_slot = -1;
		if (standard_output.read_fd >= 0) {
			output_slot = static_cast<int>(poll_count);
			poll_fds[poll_count++] = {standard_output.read_fd, POLLIN, 0};
		}
		if (standard_error.read_fd >= 0) {
			error_slot = static_cast<int>(poll_count);
			poll_fds[poll_count++] = {standard_error.read_fd, POLLIN, 0};
		}
		auto poll_result = poll(poll_fds, poll_count, PROCESS_POLL_INTERVAL_MS);
		if (poll_result < 0) {
			if (errno == EINTR) {
				continue;
			}
			read_error = errno;
			break;
		}
		if (poll_result == 0) {
			continue;
		}
		// POLLHUP without POLLIN means the write end closed; read() then reports end of file.
		if (output_slot >= 0 && poll_fds[output_slot].revents != 0 &&
		    !ReadPipeChunk(standard_output.read_fd, output, output_too_large, read_error)) {
			standard_output.CloseRead();
		}
		if (error_slot >= 0 && poll_fds[error_slot].revents != 0 &&
		    !ReadPipeChunk(standard_error.read_fd, error_output, error_too_large, read_error)) {
			standard_error.CloseRead();
		}
		if (read_error != 0 || output_too_large) {
			break; // stop reading: a runaway converter must not be drained forever
		}
	}
	standard_output.CloseRead();
	standard_error.CloseRead();

	if (timed_out || interrupted || read_error != 0 || output_too_large) {
		kill(process_id, SIGKILL);
	}
	int status = 0;
	pid_t wait_result;
	do {
		wait_result = waitpid(process_id, &status, 0);
	} while (wait_result < 0 && errno == EINTR);
	if (interrupted) {
		throw InterruptException();
	}
	if (timed_out) {
		throw IOException("ascii-image-converter timed out after %s ms (see pixdb_ascii_timeout_ms)",
		                  std::to_string(timeout_ms));
	}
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
		throw IOException("ascii-image-converter failed with exit code %d: %s", exit_code,
		                  FailureDetail(output, error_output));
	}
	return output;
}
#endif

bool LooksLikeGif(ClientContext &context, const string &image_path) {
	if (FileSystem::IsRemoteFile(image_path)) {
		auto query = image_path.find_first_of("?#");
		auto location = StringUtil::Lower(image_path.substr(0, query));
		return StringUtil::EndsWith(location, ".gif");
	}
	try {
		auto &fs = FileSystem::GetFileSystem(context);
		auto handle = fs.OpenFile(image_path, FileFlags::FILE_FLAGS_READ);
		return DetectImageFormat(*handle) == "gif";
	} catch (std::exception &) {
		// Missing or unreadable files are reported by the converter with its own message.
		return false;
	}
}

string RenderNative(ClientContext &context, const string &image_path, const AsciiSettings &settings) {
	AsciiRenderOptions options;
	options.width = settings.width;
	options.height = settings.height;
	options.custom_map = settings.custom_map;
	options.color = settings.color;
	options.grayscale = settings.grayscale;
	options.negative = settings.negative;
	options.complex = settings.complex;
	options.braille = settings.braille;
	options.dither = settings.dither;
	options.threshold = settings.threshold;
	options.flip_x = settings.flip_x;
	options.flip_y = settings.flip_y;
	auto &fs = FileSystem::GetFileSystem(context);
	return RenderAsciiImage(fs, image_path, options);
}

string RunConverter(ClientContext &context, const string &image_path, const AsciiSettings &settings) {
	if (image_path.empty()) {
		throw InvalidInputException("pixdb_ascii image path cannot be empty");
	}
	// The native renderer reads through DuckDB's file system, so DuckDB's own access controls apply to it.
	if (settings.renderer == "native") {
		return RenderNative(context, image_path, settings);
	}
	// The converter is an external process that DuckDB cannot sandbox, so honor enable_external_access.
	if (!Settings::Get<EnableExternalAccessSetting>(DBConfig::GetConfig(context))) {
		throw PermissionException("pixdb_ascii is disabled because enable_external_access is false");
	}
	if (FileSystem::IsRemoteFile(image_path) && !settings.allow_urls) {
		throw PermissionException("pixdb_ascii URL input is disabled; SET pixdb_ascii_allow_urls = true to enable it");
	}
	// ascii-image-converter plays GIFs as an endless animation, which would never return a result.
	if (LooksLikeGif(context, image_path)) {
		throw InvalidInputException("pixdb_ascii does not support GIF input: '%s'", image_path);
	}
	auto arguments = BuildArguments(image_path, settings);
	return RunProcess(context, arguments, settings.timeout_ms);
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
	auto &context = state.GetContext();
	auto settings = ReadSettings(context);
	auto &path_vector = args.data[0];
	UnaryExecutor::Execute<string_t, string_t>(path_vector, result, args.size(), [&](string_t path) {
		auto output = RunConverter(context, path.GetString(), settings);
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
	return_types.emplace_back(LogicalType::VARCHAR);
	names.emplace_back("ascii_line");
	return make_uniq<AsciiLinesBindData>(std::move(image_path), std::move(settings));
}

unique_ptr<GlobalTableFunctionState> PixdbAsciiLinesInit(ClientContext &context, TableFunctionInitInput &input) {
	auto &bind_data = input.bind_data->Cast<AsciiLinesBindData>();
	auto result = make_uniq<AsciiLinesGlobalState>();
	result->lines = SplitAsciiLines(RunConverter(context, bind_data.image_path, bind_data.settings));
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

// Reject out-of-range values at SET time instead of when a function first runs.
void ValidateRendererSetting(ClientContext &, SetScope, Value &parameter) {
	if (!parameter.IsNull()) {
		auto renderer = StringValue::Get(parameter);
		if (renderer != "native" && renderer != "converter") {
			throw InvalidInputException("pixdb_ascii_renderer must be 'native' or 'converter'");
		}
	}
}

void ValidateConverterPathSetting(ClientContext &, SetScope, Value &parameter) {
	if (!parameter.IsNull() && StringValue::Get(parameter).empty()) {
		throw InvalidInputException("pixdb_ascii_converter_path cannot be empty");
	}
}

void ValidateWidthSetting(ClientContext &, SetScope, Value &parameter) {
	auto width = parameter.GetValue<uint64_t>();
	if (width == 0 || width > 1000) {
		throw InvalidInputException("pixdb_ascii_width must be between 1 and 1000");
	}
}

void ValidateHeightSetting(ClientContext &, SetScope, Value &parameter) {
	if (parameter.GetValue<uint64_t>() > 1000) {
		throw InvalidInputException("pixdb_ascii_height must be between 0 and 1000");
	}
}

void ValidateThresholdSetting(ClientContext &, SetScope, Value &parameter) {
	if (parameter.GetValue<uint64_t>() > 255) {
		throw InvalidInputException("pixdb_ascii_threshold must be between 0 and 255");
	}
}

void ValidateMapSetting(ClientContext &, SetScope, Value &parameter) {
	if (!parameter.IsNull() && StringValue::Get(parameter).size() > 4096) {
		throw InvalidInputException("pixdb_ascii_map cannot exceed 4096 bytes");
	}
}

void RegisterAsciiSettings(ExtensionLoader &loader) {
	auto &config = DBConfig::GetConfig(loader.GetDatabaseInstance());
	config.AddExtensionOption("pixdb_ascii_renderer", "ASCII renderer: 'native' or 'converter'", LogicalType::VARCHAR,
	                          Value("native"), ValidateRendererSetting);
	config.AddExtensionOption("pixdb_ascii_converter_path", "Path to the ascii-image-converter executable",
	                          LogicalType::VARCHAR, Value("ascii-image-converter"), ValidateConverterPathSetting);
	config.AddExtensionOption("pixdb_ascii_width", "ASCII output width in characters", LogicalType::UBIGINT,
	                          Value::UBIGINT(80), ValidateWidthSetting);
	config.AddExtensionOption("pixdb_ascii_height", "ASCII output height; zero preserves aspect ratio",
	                          LogicalType::UBIGINT, Value::UBIGINT(0), ValidateHeightSetting);
	config.AddExtensionOption("pixdb_ascii_map", "Custom character map ordered darkest to lightest",
	                          LogicalType::VARCHAR, Value(""), ValidateMapSetting);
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
	                          Value::UBIGINT(128), ValidateThresholdSetting);
	config.AddExtensionOption("pixdb_ascii_timeout_ms",
	                          "Maximum converter run time in milliseconds; zero disables the timeout",
	                          LogicalType::UBIGINT, Value::UBIGINT(30000));
	config.AddExtensionOption("pixdb_ascii_allow_urls",
	                          "Allow the converter to fetch http(s) URLs; bypasses DuckDB's network controls",
	                          LogicalType::BOOLEAN, Value(false));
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
