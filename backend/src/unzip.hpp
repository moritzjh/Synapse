#pragma once

#include <cstdint>
#include <string>

// Takes one file out of a zip archive held in memory (stored or deflated, no zip64, no encryption).
// Used for downloads whose checksum is known. Throws std::runtime_error if the entry is missing,
// damaged or larger than `max_size`.
std::string unzip_entry(const std::string& zip, const std::string& name, size_t max_size);
