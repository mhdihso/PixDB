#pragma once

#include "duckdb.hpp"

namespace duckdb {
namespace pixdb {

// Registers embedding and vector-search integration.
void RegisterVectorModule(ExtensionLoader &loader);

} // namespace pixdb
} // namespace duckdb
