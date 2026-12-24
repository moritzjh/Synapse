#include "models.hpp"

#include <curl/curl.h>

#include <fstream>
#include <iostream>

#include "settings.hpp"
#include "sha256.hpp"

namespace fs = std::filesystem;
using json = nlohmann::json;

const std::vector<ModelManager::Model>& ModelManager::catalog() {
  // Chosen with scripts/model-eval/pairs.py: of the notes written for checking it finds about 40 % more that belong together
  // than the shipped e5-small, with no larger share of wrong ones. MIT licence.
  static const std::vector<Model> models = {
      {"bekko-embedding-v1-a25m",
       "bekko-embedding-v1-a25m",
       "hotchpotch/bekko-embedding-v1-a25m",
       "44f0b8af0f487acd0ccf1a7cb7ae7a29a6dfc09c",
       {{"onnx/model.onnx", "model.onnx", 199300251, "d676a3d4f769e63de4bf6778068761eced1721f29b1b6909e94b3f9544e2edd3"},
        {"tokenizer.json", "tokenizer.json", 34363442, "8bd47075711f75a143d1b78e01a41cc65c1c591b00d3cfeffc23db07adce1392"}},
       {{"prefix", ""}, {"max_tokens", 512}, {"link_threshold", 0.32}, {"centred_threshold", 0.25}, {"remove_language", true}}},
      // The one offered before: stays for those who have it, is no longer offered to others.
      {"paraphrase-multilingual-mpnet-q8",
       "paraphrase-multilingual-mpnet-base-v2",
       "Xenova/paraphrase-multilingual-mpnet-base-v2",
       "e5d116277351513fd260955ece953ecddde7046e",
       {{"onnx/model_quantized.onnx", "model.onnx", 278647663,
         "280b5fe103cc79d891d672f47826067835b7feed8b0b1865e34ed38f21719b49"},
        {"tokenizer.json", "tokenizer.json", 17082913, "b60b6b43406a48bf3638526314f3d232d97058bc93472ff2de930d43686fa441"}},
       {{"prefix", ""}, {"max_tokens", 128}, {"max_windows", 24}, {"link_threshold", 0.30}, {"centred_threshold", 0.40}},
       true},
  };
  return models;
}

namespace {

const ModelManager::Model* find(const std::string& id) {
  for (const auto& m : ModelManager::catalog())
    if (m.id == id) return &m;
  return nullptr;
}

uint64_t total_size(const ModelManager::Model& m) {
  uint64_t n = 0;
  for (const auto& f : m.files) n += f.size;
  return n;
}

struct Sink {
  std::ofstream* out;
  Sha256* hash;
  std::atomic<uint64_t>* done;
  std::atomic<bool>* cancel;
};

size_t on_write(char* data, size_t size, size_t n, void* user) {
  auto* s = static_cast<Sink*>(user);
  size_t len = size * n;
  s->out->write(data, static_cast<std::streamsize>(len));
  s->hash->update(data, len);
  *s->done += len;
  return s->out->good() ? len : 0;
}

int on_progress(void* user, curl_off_t, curl_off_t, curl_off_t, curl_off_t) {
  return static_cast<Sink*>(user)->cancel->load() ? 1 : 0;  // non-zero aborts the transfer
}

}  // namespace

std::string download_file(const std::string& url, const fs::path& to, const std::string& sha256, std::atomic<uint64_t>& done, std::atomic<bool>& cancel) {
  std::ofstream out(to, std::ios::binary);
  if (!out) return "not-writable";
  Sha256 hash;
  Sink sink{&out, &hash, &done, &cancel};
  CURL* curl = curl_easy_init();
  if (!curl) return "download";
  char err[CURL_ERROR_SIZE] = {0};
  curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
  curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);  // Hugging Face redirects to its CDN
  curl_easy_setopt(curl, CURLOPT_MAXREDIRS, 5L);
  curl_easy_setopt(curl, CURLOPT_FAILONERROR, 1L);
  curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, on_write);
  curl_easy_setopt(curl, CURLOPT_WRITEDATA, &sink);
  curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
  curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, on_progress);
  curl_easy_setopt(curl, CURLOPT_XFERINFODATA, &sink);
  curl_easy_setopt(curl, CURLOPT_ERRORBUFFER, err);
  curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
  curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 20L);
  curl_easy_setopt(curl, CURLOPT_LOW_SPEED_LIMIT, 1L);  // give up if nothing arrives for a minute
  curl_easy_setopt(curl, CURLOPT_LOW_SPEED_TIME, 60L);
  curl_easy_setopt(curl, CURLOPT_USERAGENT, "Synapse");
#ifdef CURLSSLOPT_NATIVE_CA
  curl_easy_setopt(curl, CURLOPT_SSL_OPTIONS, static_cast<long>(CURLSSLOPT_NATIVE_CA));  // Windows certificate store
#endif
  CURLcode rc = curl_easy_perform(curl);
  curl_easy_cleanup(curl);
  out.close();
  if (cancel) return "cancelled";
  if (rc != CURLE_OK) return std::string("download: ") + (err[0] ? err : curl_easy_strerror(rc));
  if (!out) return "not-writable";
  return hash.hex() == sha256 ? "" : "checksum";
}

ModelManager::ModelManager(fs::path dir, std::string builtin_dir) : dir_(std::move(dir)), builtin_dir_(std::move(builtin_dir)) {
  // leftovers of an interrupted download
  std::error_code ec;
  for (const auto& m : catalog()) {
    fs::remove_all(dir_ / (m.id + ".part"), ec);
    // a model downloaded by an older version gets the settings of this one
    const fs::path file = dir_ / m.id / "synapse.json";
    std::ifstream in(file);
    if (!in || json::parse(in, nullptr, false) == m.config) continue;
    in.close();
    const fs::path next = dir_ / m.id / "synapse.json.new";
    {
      std::ofstream out(next);
      out << m.config.dump();
      out.close();
      if (!out) continue;
    }
    fs::rename(next, file, ec);
  }
}

ModelManager::~ModelManager() {
  cancel();
  if (thread_.joinable()) thread_.join();
}

std::string ModelManager::dir_of(const std::string& id) const {
  if (id == "builtin" || id.empty()) return builtin_dir_;
  if (!find(id)) return "";
  fs::path d = dir_ / id;
  std::error_code ec;
  return fs::exists(d / "synapse.json", ec) ? paths::str(d) : "";
}

bool ModelManager::download(const std::string& id) {
  const Model* m = find(id);
  if (!m) return false;
  std::lock_guard lock(mu_);
  if (job_running_) return false;
  if (thread_.joinable()) thread_.join();
  job_id_ = id;
  job_error_.clear();
  job_running_ = true;
  job_done_ = 0;
  job_total_ = total_size(*m);
  cancel_ = false;
  thread_ = std::thread([this, model = *m] { run(model); });
  return true;
}

void ModelManager::cancel() { cancel_ = true; }

bool ModelManager::remove(const std::string& id) {
  if (!find(id)) return false;
  {
    std::lock_guard lock(mu_);
    if (job_running_ && job_id_ == id) return false;
  }
  std::error_code ec;
  fs::remove_all(dir_ / id, ec);
  return !ec;
}

void ModelManager::run(Model m) {
  fs::path part = dir_ / (m.id + ".part");
  std::string error;
  std::error_code ec;
  fs::remove_all(part, ec);
  fs::create_directories(part, ec);
  if (ec) error = "not-writable";

  for (const auto& f : m.files) {
    if (!error.empty()) break;
    error = download_file("https://huggingface.co/" + m.repo + "/resolve/" + m.revision + "/" + f.path, part / f.target, f.sha256, job_done_, cancel_);
  }

  if (error.empty()) {
    std::ofstream cfg(part / "synapse.json");
    cfg << m.config.dump(2) << "\n";
    cfg.close();
    fs::remove_all(dir_ / m.id, ec);
    fs::rename(part, dir_ / m.id, ec);
    if (ec) error = "not-writable";
  }
  if (!error.empty()) {
    fs::remove_all(part, ec);
    std::cerr << "model download " << m.id << " failed: " << error << "\n";
  }
  std::lock_guard lock(mu_);
  job_error_ = error;
  job_running_ = false;
}

json ModelManager::describe(const std::string& active) const {
  json models = json::array();
  if (!builtin_dir_.empty())
    models.push_back({{"id", "builtin"},
                      {"label", fs::path(builtin_dir_).filename().string()},
                      {"builtin", true},
                      {"installed", true},
                      {"active", active == "builtin"},
                      {"size", 0}});
  for (const auto& m : catalog()) {
    if (m.superseded && dir_of(m.id).empty()) continue;
    models.push_back({{"id", m.id},
                      {"label", m.label},
                      {"builtin", false},
                      {"installed", !dir_of(m.id).empty()},
                      {"active", active == m.id},
                      {"superseded", m.superseded},
                      {"size", total_size(m)}});
  }
  std::lock_guard lock(mu_);
  json job = nullptr;
  if (!job_id_.empty())
    job = {{"id", job_id_},
           {"running", job_running_},
           {"done", job_done_.load()},
           {"total", job_total_},
           {"error", job_error_}};
  return {{"active", active}, {"models", models}, {"download", job}};
}
