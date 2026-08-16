#include "pixdb/ingestion/ingestion.hpp"

namespace duckdb {
namespace pixdb {

void RegisterIngestionModule(ExtensionLoader &) {
	// Ingestion behavior will be added after the SQL surface is defined.
}

} // namespace pixdb
} // namespace duckdb
