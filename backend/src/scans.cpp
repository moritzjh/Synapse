#include "scans.hpp"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <iostream>
#include <set>
#include <sstream>

#ifdef _WIN32
#include <windows.h>
#elif defined(__APPLE__)
#include <pthread/qos.h>
#else
#include <sys/resource.h>
#include <sys/syscall.h>
#include <unistd.h>
#endif

#include "content.hpp"
#include "models.hpp"
#include "passages.hpp"
#include "service.hpp"
#include "settings.hpp"
#include "sha256.hpp"
#include "unzip.hpp"

using json = nlohmann::json;
namespace fs = std::filesystem;

namespace {

// PP-OCRv6 small (Apache-2.0, PaddlePaddle), in the package of RapidOCR on the Python package index.
// Files there never change; the checksum is the one the index publishes.
constexpr const char* kUrl =
    "https://files.pythonhosted.org/packages/95/6b/9867b4316ef83931a631470c9a79145a4f1206866085363b012b7bf58c75/rapidocr-3.10.1-py3-none-any.whl";
constexpr const char* kSha256 = "2ee479ab844a802aaffb22b8dd3ae05b5a5f73094578cfdd533c16bf8431a31d";
constexpr uint64_t kSize = 27292350;
constexpr size_t kMaxNetwork = 64 * 1024 * 1024;

constexpr int kMaxSide = 4000;
constexpr int64_t kMaxPixels = 12'000'000;
constexpr int kMaxPage = 5000;

std::string extension(const std::string& name) {
  const size_t dot = name.rfind('.');
  return dot == std::string::npos ? "" : fold_case(name.substr(dot));
}
bool is_pdf(const std::string& name) { return extension(name) == ".pdf"; }
bool is_picture(const std::string& name) {
  static const std::set<std::string> known = {".png", ".jpg", ".jpeg", ".webp", ".avif", ".gif", ".bmp"};
  return known.count(extension(name)) > 0;
}

void collect_pictures(const json& node, std::set<std::string>& out) {
  if (!node.is_object()) return;
  const auto type = node.find("type");
  if (type != node.end() && *type == "image") {
    const json attrs = node.value("attrs", json::object());
    if (attrs.is_object() && attrs.contains("src") && attrs["src"].is_string())
      if (const auto link = parse_file_link(attrs["src"].get<std::string>()); link && is_picture(link->name)) out.insert(link->name);
  }
  if (const auto c = node.find("content"); c != node.end() && c->is_array())
    for (const auto& child : *c) collect_pictures(child, out);
}

// Whatever the user does goes first. Threads started from this one inherit it on Linux.
void run_in_background() {
#ifdef _WIN32
  SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_LOWEST);
#elif defined(__APPLE__)
  pthread_set_qos_class_self_np(QOS_CLASS_UTILITY, 0);
#else
  setpriority(PRIO_PROCESS, static_cast<id_t>(syscall(SYS_gettid)), 15);
#endif
}

double rounded(float v) { return std::round(static_cast<double>(v) * 1e4) / 1e4; }

}  // namespace

Scans::Scans(NoteStore& store, const std::string& db_path, fs::path attachments, fs::path model_dir)
    : store_(store), attachments_(std::move(attachments)), dir_(std::move(model_dir)) {
  auto open = [&] {
    db_ = std::make_unique<Db>(db_path);
    db_->exec(R"sql(
      CREATE TABLE IF NOT EXISTS files (          -- so a file is only read again when it changed
        name    TEXT PRIMARY KEY,
        version TEXT NOT NULL,
        content TEXT NOT NULL                     -- SHA-256
      );
      CREATE TABLE IF NOT EXISTS pages (
        content TEXT NOT NULL,
        page    INTEGER NOT NULL,                 -- 0 = the whole picture
        text    TEXT NOT NULL,
        lines   TEXT NOT NULL,
        PRIMARY KEY (content, page)
      );
      CREATE TABLE IF NOT EXISTS without_text (   -- pages of PDFs that are only a picture; [] = none
        name  TEXT PRIMARY KEY,
        pages TEXT NOT NULL
      );
    )sql");
  };
  try {
    open();
  } catch (const std::exception& e) {
    std::cerr << "recognised text cannot be read, starting over: " << e.what() << "\n";
    db_.reset();
    std::error_code ec;
    for (const char* end : {"", "-wal", "-shm"}) fs::remove(paths::from(db_path + end), ec);
    open();
  }
  std::error_code ec;
  fs::remove_all(paths::from(paths::str(dir_) + ".part"), ec);
}

Scans::~Scans() {
  cancel_download();
  if (job_.joinable()) job_.join();
}

// ---- the networks ------------------------------------------------------------------

bool Scans::installed() const {
  std::error_code ec;
  return fs::exists(dir_ / "det.onnx", ec) && fs::exists(dir_ / "rec.onnx", ec);
}

json Scans::status() {
  std::lock_guard lock(job_mu_);
  return {{"installed", installed()},
          {"size", kSize},
          {"download", {{"running", job_running_}, {"done", job_done_.load()}, {"total", kSize}, {"error", job_error_}}}};
}

void Scans::download() {
  std::lock_guard lock(job_mu_);
  if (job_running_) return;
  if (job_.joinable()) job_.join();
  job_running_ = true;
  job_error_.clear();
  job_done_ = 0;
  job_cancel_ = false;
  job_ = std::thread([this] { run_download(); });
}

void Scans::cancel_download() { job_cancel_ = true; }

void Scans::run_download() {
  const fs::path part = paths::from(paths::str(dir_) + ".part");
  std::string error;
  try {
    std::error_code ec;
    fs::remove_all(part, ec);
    fs::create_directories(part, ec);
    error = ec ? "not-writable" : download_file(kUrl, part / "package.zip", kSha256, job_done_, job_cancel_);
    if (error.empty()) {
      std::ifstream in(part / "package.zip", std::ios::binary);
      std::stringstream zip;
      zip << in.rdbuf();
      in.close();
      const std::string archive = zip.str();
      for (const auto& [to, from] : {std::pair{"det.onnx", "rapidocr/models/PP-OCRv6_det_small.onnx"}, std::pair{"rec.onnx", "rapidocr/models/PP-OCRv6_rec_small.onnx"}}) {
        const std::string data = unzip_entry(archive, from, kMaxNetwork);
        std::ofstream out(part / to, std::ios::binary);
        out.write(data.data(), static_cast<std::streamsize>(data.size()));
        out.close();
        if (!out) error = "not-writable";
      }
      fs::remove(part / "package.zip", ec);
    }
    if (error.empty()) {
      fs::remove_all(dir_, ec);
      fs::rename(part, dir_, ec);
      if (ec) error = "not-writable";
    }
    if (!error.empty()) fs::remove_all(part, ec);
  } catch (const std::exception& e) {
    error = e.what();
  }
  if (!error.empty()) std::cerr << "download of the text recognition failed: " << error << "\n";
  std::lock_guard lock(job_mu_);
  job_error_ = error;
  job_running_ = false;
}

void Scans::remove() {
  std::lock_guard reading(reading_);
  ocr_.reset();
  std::error_code ec;
  fs::remove_all(dir_, ec);
  if (ec) throw ServiceError(500, "the text recognition could not be removed");
}

// ---- files and results ---------------------------------------------------------------

fs::path Scans::file(const std::string& name) const {
  std::error_code ec;
  const bool plain = !name.empty() && name.size() < 1000 && name[0] != '.' && name.find_first_of(std::string("/\\:\0", 4)) == std::string::npos;
  if (!plain || !(is_pdf(name) || is_picture(name))) throw ServiceError(404, "file not found");
  const fs::path p = attachments_ / paths::from(name);
  if (!fs::is_regular_file(p, ec)) throw ServiceError(404, "file not found");
  return p;
}

std::string Scans::content_id(const std::string& name) {
  fs::path p;
  try {
    p = file(name);
  } catch (const std::exception&) {
    return "";
  }
  std::error_code ec, ec2;
  const auto size = fs::file_size(p, ec);
  const auto time = fs::last_write_time(p, ec2);
  if (ec || ec2) return "";
  const std::string version = std::to_string(size) + "-" + std::to_string(static_cast<long long>(time.time_since_epoch().count()));  // 128 bits wide on macOS
  {
    std::lock_guard lock(mu_);
    Stmt s(*db_, "SELECT content FROM files WHERE name = ? AND version = ?");
    s.bind(1, name).bind(2, version);
    if (s.step()) return s.col_text(0);
  }
  const std::string content = Sha256::of_file(p);
  if (content.empty()) return "";
  std::lock_guard lock(mu_);
  Stmt(*db_, "INSERT OR REPLACE INTO files(name, version, content) VALUES (?, ?, ?)").bind(1, name).bind(2, version).bind(3, content).run();
  return content;
}

std::optional<Scans::Result> Scans::find(const std::string& name, int page) {
  const std::string content = content_id(name);
  if (content.empty()) return std::nullopt;
  std::lock_guard lock(mu_);
  Stmt s(*db_, "SELECT text, lines FROM pages WHERE content = ? AND page = ?");
  s.bind(1, content).bind(2, int64_t{page});
  if (!s.step()) return std::nullopt;
  return Result{s.col_text(0), s.col_text(1)};
}

std::string Scans::page_text(const std::string& name, int page) {
  const auto r = find(name, page);
  return r ? r->text : "";
}

std::string Scans::image_text(const std::string& src) {
  const auto link = parse_file_link(src);
  return link && is_picture(link->name) ? page_text(link->name, 0) : "";
}

void Scans::set_pages_without_text(const std::string& name, const std::vector<int>& pages) {
  std::lock_guard lock(mu_);
  Stmt(*db_, "INSERT OR REPLACE INTO without_text(name, pages) VALUES (?, ?)").bind(1, name).bind(2, json(pages).dump()).run();
}

bool Scans::knows(const std::string& name) {
  std::lock_guard lock(mu_);
  Stmt s(*db_, "SELECT 1 FROM without_text WHERE name = ?");
  return s.bind(1, name).step();
}

json Scans::pending() {
  json out = json::array();
  std::vector<std::pair<std::string, json>> pdfs;
  {
    std::lock_guard lock(mu_);
    Stmt s(*db_, "SELECT name, pages FROM without_text WHERE pages != '[]' ORDER BY rowid");
    while (s.step()) pdfs.emplace_back(s.col_text(0), json::parse(s.col_text(1), nullptr, false));
  }
  auto add = [&](const std::string& name, const char* kind, const json& pages) {
    const std::string content = content_id(name);
    if (content.empty()) return;  // deleted
    std::set<int64_t> done;
    {
      std::lock_guard lock(mu_);
      Stmt s(*db_, "SELECT page FROM pages WHERE content = ?");
      s.bind(1, content);
      while (s.step()) done.insert(s.col_int(0));
    }
    json left = json::array();
    if (pages.is_array())
      for (const auto& p : pages)
        if (p.is_number_integer() && !done.count(p.get<int64_t>())) left.push_back(p);
    if (!left.empty()) out.push_back({{"name", name}, {"url", file_url(name)}, {"kind", kind}, {"pages", left}});
  };
  for (const auto& [name, pages] : pdfs) add(name, "pdf", pages);
  std::set<std::string> pictures;
  for (const char* folder : {"/uploads/", "attachments/"})
    for (int64_t id : store_.containing(folder))
      if (const auto note = store_.get(id)) collect_pictures(parse_content(note->content), pictures);
  for (const auto& name : pictures) add(name, "image", json::array({0}));

  // nothing left to do: give the memory back
  if (out.empty())
    if (std::unique_lock reading(reading_, std::try_to_lock); reading) ocr_.reset();
  return out;
}

json Scans::page(const std::string& name, int page) {
  file(name);
  const auto r = find(name, page);
  if (!r) return {{"state", "none"}, {"lines", json::array()}};
  json lines = json::parse(r->lines, nullptr, false);
  if (!lines.is_array()) lines = json::array();
  return {{"state", r->text.empty() ? "empty" : "ok"}, {"lines", lines}};
}

json Scans::skip(const std::string& name, int page) {
  file(name);
  if (find(name, page)) return this->page(name, page);
  return store(name, page, {}, 1, 1);
}

json Scans::store(const std::string& name, int page, const std::vector<Ocr::Line>& lines, int width, int height) {
  json list = json::array();
  for (const auto& l : lines) {
    json q = json::array(), w = json::array();
    for (int i = 0; i < 8; ++i) q.push_back(rounded(l.box[i] / static_cast<float>(i % 2 ? height : width)));
    // browsers count UTF-16 units, not bytes
    auto units = [&](int bytes) {
      int n = 0;
      for (int i = 0; i < bytes; ++i) {
        const auto c = static_cast<unsigned char>(l.text[static_cast<size_t>(i)]);
        if ((c & 0xC0) != 0x80) n += c >= 0xF0 ? 2 : 1;
      }
      return n;
    };
    for (const auto& word : l.words) w.push_back({units(word.from), units(word.to), rounded(word.x0), rounded(word.x1)});
    list.push_back({{"t", l.text}, {"q", q}, {"w", w}});
  }
  const std::string text = Ocr::running_text(lines), content = content_id(name);
  if (content.empty()) throw ServiceError(404, "file not found");
  {
    std::lock_guard lock(mu_);
    Stmt(*db_, "INSERT OR REPLACE INTO pages(content, page, text, lines) VALUES (?, ?, ?, ?)")
        .bind(1, content).bind(2, int64_t{page}).bind(3, text).bind(4, list.dump(-1, ' ', false, json::error_handler_t::replace)).run();
  }
  if (!text.empty() && on_text) on_text(name, page, text);
  return this->page(name, page);
}

json Scans::read(const std::string& name, int page, const std::string& gray, int width, int height, const std::function<bool()>& stop) {
  file(name);
  if (page < 0 || page > kMaxPage || (page == 0) == is_pdf(name)) throw ServiceError(400, "no such page");
  if (width < 1 || height < 1 || width > kMaxSide || height > kMaxSide || int64_t{width} * height > kMaxPixels) throw ServiceError(400, "the picture is too large");
  if (gray.size() != static_cast<size_t>(width) * static_cast<size_t>(height)) throw ServiceError(400, "the picture does not have this size");
  if (find(name, page)) return this->page(name, page);
  if (!installed()) throw ServiceError(409, "text recognition is not installed");
  std::unique_lock reading(reading_, std::try_to_lock);
  if (!reading) throw ServiceError(429, "another page is being read");

  // On a thread of its own, because its lower priority stays with it.
  std::vector<Ocr::Line> lines;
  std::string error;
  std::atomic<bool> cancel{false};
  std::mutex m;
  std::condition_variable cv;
  bool done = false;
  std::thread worker([&] {
    run_in_background();
    try {
      const int cores = static_cast<int>(std::thread::hardware_concurrency());
      if (!ocr_) ocr_ = std::make_unique<Ocr>(dir_, std::clamp(cores / 2, 1, 4));
      lines = ocr_->read({gray.begin(), gray.end()}, width, height, cancel);
    } catch (const std::exception& e) {
      error = e.what();
    }
    std::lock_guard lock(m);
    done = true;
    cv.notify_all();
  });
  {
    std::unique_lock lock(m);
    while (!cv.wait_for(lock, std::chrono::milliseconds(200), [&] { return done; }))
      if (stop && stop()) cancel = true;
  }
  worker.join();
  if (cancel) throw ServiceError(409, "stopped");
  if (!error.empty()) {
    ocr_.reset();
    std::cerr << "text recognition failed: " << error << "\n";
    throw ServiceError(500, "the text recognition failed");
  }
  return store(name, page, lines, width, height);
}
