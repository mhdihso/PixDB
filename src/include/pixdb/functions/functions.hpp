#pragma once

#include "duckdb.hpp"

namespace duckdb {
namespace pixdb {

// Registers PixDB's scalar, aggregate, and table functions.
void RegisterFunctions(ExtensionLoader &loader);

} // namespace pixdb
} // namespace duckdb
