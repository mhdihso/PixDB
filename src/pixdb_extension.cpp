#define DUCKDB_EXTENSION_MAIN

#include "pixdb_extension.hpp"

#include "pixdb/functions/functions.hpp"
#include "pixdb/image/image.hpp"
#include "pixdb/ingestion/ingestion.hpp"
#include "pixdb/vector/vector.hpp"

namespace duckdb {

static void LoadInternal(ExtensionLoader &loader) {
	pixdb::RegisterFunctions(loader);
	pixdb::RegisterImageModule(loader);
	pixdb::RegisterIngestionModule(loader);
	pixdb::RegisterVectorModule(loader);
}

void PixdbExtension::Load(ExtensionLoader &loader) {
	LoadInternal(loader);
}

std::string PixdbExtension::Name() {
	return "pixdb";
}

std::string PixdbExtension::Version() const {
#ifdef EXT_VERSION_PIXDB
	return EXT_VERSION_PIXDB;
#else
	return "";
#endif
}

} // namespace duckdb

extern "C" {

DUCKDB_CPP_EXTENSION_ENTRY(pixdb, loader) {
	duckdb::LoadInternal(loader);
}
}
