#pragma once

#include <filesystem>
#include <string>

// Saves a page or site the user made in the desktop app into their Downloads folder: not every system web
// view can save a file by itself. Only .html and .zip; an existing file is never replaced. Returns where
// it went, throws ServiceError.
std::filesystem::path save_download(const std::string& name, const std::string& data);
