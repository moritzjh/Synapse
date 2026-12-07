#pragma once

// Small shims so the backend also builds with MSVC (desktop app on Windows).
#include <ctime>

#ifdef _WIN32
inline std::tm* localtime_r(const std::time_t* t, std::tm* out) { return localtime_s(out, t) == 0 ? out : nullptr; }
#endif
