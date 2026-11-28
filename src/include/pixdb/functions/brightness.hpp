#pragma once

#include "duckdb.hpp"

namespace duckdb {
namespace pixdb {

void RegisterBrightnessFunction(ExtensionLoader &loader);

} // namespace pixdb
} // namespace duckdb
