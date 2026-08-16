#pragma once

#include "duckdb.hpp"

namespace duckdb {
namespace pixdb {

// Registers ingestion pipelines and image-oriented table functions.
void RegisterIngestionModule(ExtensionLoader &loader);

} // namespace pixdb
} // namespace duckdb
