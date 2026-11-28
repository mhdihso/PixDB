#pragma once

#include "duckdb.hpp"

namespace duckdb {
namespace pixdb {

void RegisterImageInfoFunction(ExtensionLoader &loader);

} // namespace pixdb
} // namespace duckdb
