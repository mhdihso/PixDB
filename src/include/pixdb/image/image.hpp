#pragma once

#include "duckdb.hpp"

namespace duckdb {
namespace pixdb {

// Registers image decoding and feature-extraction capabilities.
void RegisterImageModule(ExtensionLoader &loader);

} // namespace pixdb
} // namespace duckdb
