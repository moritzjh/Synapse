#include "save_file.hpp"

#include <algorithm>
#include <fstream>

#include "service.hpp"
#include "settings.hpp"
#include "vault.hpp"

namespace fs = std::filesystem;

fs::path save_download(const std::string& name, const std::string& data) {
  const size_t dot = name.rfind('.');
  const std::string ext = dot == std::string::npos ? "" : name.substr(dot);
  if (ext != ".html" && ext != ".zip") throw ServiceError(400, "only .html and .zip files");
  std::string stem = name.substr(0, dot);
  std::replace(stem.begin(), stem.end(), '/', '-');
  stem = Vault::clean_folder(stem);
  if (stem.empty()) stem = "Synapse";
  std::error_code ec;
  fs::path dir = paths::home() / "Downloads";
  if (!fs::is_directory(dir, ec)) dir = paths::home();
  fs::path file = dir / paths::from(stem + ext);
  for (int n = 2; fs::exists(file, ec); ++n) file = dir / paths::from(stem + " " + std::to_string(n) + ext);
  std::ofstream out(file, std::ios::binary);
  out.write(data.data(), static_cast<std::streamsize>(data.size()));
  out.close();
  if (!out) {
    fs::remove(file, ec);
    throw ServiceError(500, "the file could not be saved");
  }
  return file;
}
