#pragma once

#include <string>
#include <string_view>

// Compressed for the way to a browser: quick rather than as small as possible. "" if that fails.
std::string gzip(std::string_view data);
