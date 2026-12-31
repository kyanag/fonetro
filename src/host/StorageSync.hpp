#pragma once

#include <filesystem>

namespace fonetro {

// Flushes core-managed save files (written by the core into the directory the
// host returned for RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY, e.g. SharpME's RMS
// files) to durable storage. The core already wrote and closed its files; this
// makes those writes survive the process being killed after backgrounding.
// Best-effort: missing directories are treated as success, unreadable files are
// skipped and reported through the return value. Never throws.
bool sync_directory_durable(const std::filesystem::path &dir);

} // namespace fonetro
