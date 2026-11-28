#include "pixdb/functions/functions.hpp"
#include "pixdb/functions/ascii.hpp"
#include "pixdb/functions/brightness.hpp"
#include "pixdb/functions/image_info.hpp"

namespace duckdb {
namespace pixdb {

void RegisterFunctions(ExtensionLoader &loader) {
	RegisterAsciiFunction(loader);
	RegisterBrightnessFunction(loader);
	RegisterImageInfoFunction(loader);
}

} // namespace pixdb
} // namespace duckdb
