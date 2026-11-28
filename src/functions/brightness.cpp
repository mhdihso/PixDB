#include "pixdb/functions/brightness.hpp"

#include "pixdb/image/brightness.hpp"

#include "duckdb/common/file_system.hpp"
#include "duckdb/common/vector_operations/unary_executor.hpp"
#include "duckdb/function/scalar_function.hpp"
#include "duckdb/main/client_context.hpp"
#include "duckdb/main/extension/extension_loader.hpp"

namespace duckdb {
namespace pixdb {

namespace {

void BrightnessFunction(DataChunk &args, ExpressionState &state, Vector &result) {
	auto &fs = FileSystem::GetFileSystem(state.GetContext());
	UnaryExecutor::Execute<string_t, double>(args.data[0], result, args.size(),
	                                         [&](string_t path) { return AverageBrightness(fs, path.GetString()); });
}

} // namespace

void RegisterBrightnessFunction(ExtensionLoader &loader) {
	// File contents can change between calls, so the function must not be constant-folded or cached.
	ScalarFunction function("pixdb_brightness", {LogicalType::VARCHAR}, LogicalType::DOUBLE, BrightnessFunction);
	function.SetVolatile();
	function.SetFallible();
	loader.RegisterFunction(function);
}

} // namespace pixdb
} // namespace duckdb
