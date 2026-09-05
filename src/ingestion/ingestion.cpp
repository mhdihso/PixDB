#include "pixdb/ingestion/ingestion.hpp"
#include "pixdb/ingestion/images.hpp"

namespace duckdb {
namespace pixdb {

void RegisterIngestionModule(ExtensionLoader &loader) {
	RegisterImagesFunction(loader);
}

} // namespace pixdb
} // namespace duckdb
