#include "ocr.hpp"

#include <onnxruntime_cxx_api.h>

#include <algorithm>
#include <cmath>
#include <functional>
#include <numeric>
#include <stdexcept>

namespace {

constexpr int kDetSide = 1600;       // longest side of the picture the lines are searched in
constexpr float kPixel = 0.3f;       // from here on a pixel belongs to a line
constexpr float kLineScore = 0.5f;   // mean of all pixels of a line
constexpr float kGrow = 1.6f;        // the network marks the core of a line, letters stick out
constexpr int kMaxLines = 1000;
constexpr int kReadHeight = 48;      // the reading network takes lines of this height
constexpr int kMaxReadWidth = 3200;
constexpr float kReadable = 0.5f;    // less sure than this is noise, a drawing or handwriting

struct Image {
  int w = 0, h = 0;
  std::vector<uint8_t> px;
  uint8_t at(int x, int y) const { return px[static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)]; }
};

struct Point {
  float x, y;
};

// A rectangle turned by any angle: centre, unit vector along the text, half width and half height.
struct Rect {
  Point c{0, 0}, u{1, 0};
  float hw = 0, hh = 0;
  Point at(float along, float down) const { return {c.x + u.x * along - u.y * down, c.y + u.y * along + u.x * down}; }
};

// Averages all pixels a new one covers, so thin strokes survive making a picture smaller.
Image resize(const Image& in, int w, int h) {
  if (in.w == w && in.h == h) return in;
  Image out{w, h, std::vector<uint8_t>(static_cast<size_t>(w) * static_cast<size_t>(h))};
  // one direction after the other: weights per target pixel
  struct Span {
    int from;
    std::vector<float> weight;
  };
  auto spans = [](int from, int to) {
    std::vector<Span> out(static_cast<size_t>(to));
    const float scale = static_cast<float>(from) / static_cast<float>(to), radius = std::max(1.f, scale);
    for (int i = 0; i < to; ++i) {
      const float mid = (static_cast<float>(i) + 0.5f) * scale - 0.5f;
      const int a = std::max(0, static_cast<int>(std::ceil(mid - radius))), b = std::min(from - 1, static_cast<int>(std::floor(mid + radius)));
      Span& s = out[static_cast<size_t>(i)];
      s.from = a;
      float sum = 0;
      for (int k = a; k <= b; ++k) s.weight.push_back(std::max(1e-4f, 1 - std::abs(static_cast<float>(k) - mid) / radius)), sum += s.weight.back();
      for (auto& x : s.weight) x /= sum;
    }
    return out;
  };
  const auto across = spans(in.w, w), down = spans(in.h, h);
  std::vector<float> rows(static_cast<size_t>(w) * static_cast<size_t>(in.h));
  for (int y = 0; y < in.h; ++y) {
    const uint8_t* src = &in.px[static_cast<size_t>(y) * static_cast<size_t>(in.w)];
    for (int x = 0; x < w; ++x) {
      const Span& s = across[static_cast<size_t>(x)];
      float v = 0;
      for (size_t k = 0; k < s.weight.size(); ++k) v += s.weight[k] * src[static_cast<size_t>(s.from) + k];
      rows[static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)] = v;
    }
  }
  std::vector<float> line(static_cast<size_t>(w));
  for (int y = 0; y < h; ++y) {
    const Span& s = down[static_cast<size_t>(y)];
    std::fill(line.begin(), line.end(), 0.f);
    for (size_t k = 0; k < s.weight.size(); ++k) {
      const float* src = &rows[(static_cast<size_t>(s.from) + k) * static_cast<size_t>(w)];
      for (size_t x = 0; x < line.size(); ++x) line[x] += s.weight[k] * src[x];
    }
    for (size_t x = 0; x < line.size(); ++x) out.px[static_cast<size_t>(y) * line.size() + x] = static_cast<uint8_t>(std::clamp(line[x] + 0.5f, 0.f, 255.f));
  }
  return out;
}

// Quarter turns clockwise.
Image turn(const Image& in, int quarters) {
  if (quarters == 0) return in;
  Image out = quarters == 2 ? Image{in.w, in.h, {}} : Image{in.h, in.w, {}};
  out.px.resize(in.px.size());
  for (int y = 0; y < out.h; ++y)
    for (int x = 0; x < out.w; ++x)
      out.px[static_cast<size_t>(y) * static_cast<size_t>(out.w) + static_cast<size_t>(x)] =
          quarters == 1 ? in.at(y, in.h - 1 - x) : quarters == 2 ? in.at(in.w - 1 - x, in.h - 1 - y) : in.at(in.w - 1 - y, x);
  return out;
}

Point turn_back(Point p, int quarters, int w, int h) {  // w, h: size before turning
  const float fw = static_cast<float>(w), fh = static_cast<float>(h);
  return quarters == 1 ? Point{p.y, fh - p.x} : quarters == 2 ? Point{fw - p.x, fh - p.y} : quarters == 3 ? Point{fw - p.y, p.x} : p;
}

// The smallest rectangle around the points: one of its sides lies on a side of their hull.
Rect smallest_rect(std::vector<Point> p) {
  std::sort(p.begin(), p.end(), [](Point a, Point b) { return a.x < b.x || (a.x == b.x && a.y < b.y); });
  std::vector<Point> hull;
  auto cross = [](Point o, Point a, Point b) { return (a.x - o.x) * (b.y - o.y) - (a.y - o.y) * (b.x - o.x); };
  for (int pass = 0; pass < 2; ++pass) {
    const size_t start = hull.size();
    for (const Point& q : p) {
      while (hull.size() >= start + 2 && cross(hull[hull.size() - 2], hull.back(), q) <= 0) hull.pop_back();
      hull.push_back(q);
    }
    hull.pop_back();
    std::reverse(p.begin(), p.end());
  }
  if (hull.empty()) hull.push_back(p.front());
  Rect best;
  float area = -1;
  for (size_t i = 0; i < hull.size(); ++i) {
    const Point a = hull[i], b = hull[(i + 1) % hull.size()];
    const float len = std::hypot(b.x - a.x, b.y - a.y);
    const Point u = len > 0 ? Point{(b.x - a.x) / len, (b.y - a.y) / len} : Point{1, 0};
    float lo_u = 1e9f, hi_u = -1e9f, lo_v = 1e9f, hi_v = -1e9f;
    for (const Point& q : hull) {
      const float s = q.x * u.x + q.y * u.y, t = -q.x * u.y + q.y * u.x;
      lo_u = std::min(lo_u, s), hi_u = std::max(hi_u, s), lo_v = std::min(lo_v, t), hi_v = std::max(hi_v, t);
    }
    const float here = (hi_u - lo_u) * (hi_v - lo_v);
    if (area >= 0 && here >= area) continue;
    area = here;
    const float s = (lo_u + hi_u) / 2, t = (lo_v + hi_v) / 2;
    best = {{s * u.x - t * u.y, s * u.y + t * u.x}, u, (hi_u - lo_u) / 2, (hi_v - lo_v) / 2};
  }
  // `u` is the direction closest to "from left to right"
  if (std::abs(best.u.x) < std::abs(best.u.y)) best.u = {-best.u.y, best.u.x}, std::swap(best.hw, best.hh);
  if (best.u.x < 0) best.u = {-best.u.x, -best.u.y};
  return best;
}

// Rectangles around everything the first network marked.
std::vector<Rect> find_rects(const float* map, int w, int h) {
  const size_t n = static_cast<size_t>(w) * static_cast<size_t>(h);
  auto index = [&](int x, int y) { return static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x); };
  std::vector<uint8_t> mask(n, 0);
  for (int y = 0; y < h; ++y)
    for (int x = 0; x < w; ++x)
      if (map[index(x, y)] > kPixel)  // one pixel thicker, or thin gaps would cut lines apart
        for (int dy = 0; dy < 2; ++dy)
          for (int dx = 0; dx < 2; ++dx)
            if (x + dx < w && y + dy < h) mask[index(x + dx, y + dy)] = 1;

  std::vector<Rect> out;
  std::vector<int> stack;
  std::vector<Point> edge;
  for (int start = 0; start < static_cast<int>(n) && out.size() < static_cast<size_t>(kMaxLines); ++start) {
    if (mask[static_cast<size_t>(start)] != 1) continue;
    edge.clear();
    stack.assign(1, start);
    mask[static_cast<size_t>(start)] = 2;
    while (!stack.empty()) {
      const int at = stack.back(), x = at % w, y = at / w;
      stack.pop_back();
      bool inside = x > 0 && y > 0 && x < w - 1 && y < h - 1;
      for (int dy = -1; dy <= 1; ++dy)
        for (int dx = -1; dx <= 1; ++dx) {
          const int nx = x + dx, ny = y + dy;
          if (nx < 0 || ny < 0 || nx >= w || ny >= h) continue;
          uint8_t& m = mask[index(nx, ny)];
          if (m == 0) inside = false;
          if (m == 1) m = 2, stack.push_back(ny * w + nx);
        }
      if (!inside) edge.push_back({static_cast<float>(x), static_cast<float>(y)});
    }
    Rect r = smallest_rect(edge);
    if (std::min(r.hw, r.hh) * 2 < 3) continue;

    float sum = 0;
    int count = 0;
    const float reach_x = std::abs(r.u.x) * r.hw + std::abs(r.u.y) * r.hh, reach_y = std::abs(r.u.y) * r.hw + std::abs(r.u.x) * r.hh;
    for (int y = std::max(0, static_cast<int>(r.c.y - reach_y)); y <= std::min(h - 1, static_cast<int>(r.c.y + reach_y) + 1); ++y)
      for (int x = std::max(0, static_cast<int>(r.c.x - reach_x)); x <= std::min(w - 1, static_cast<int>(r.c.x + reach_x) + 1); ++x) {
        const float dx = static_cast<float>(x) - r.c.x, dy = static_cast<float>(y) - r.c.y;
        if (std::abs(dx * r.u.x + dy * r.u.y) > r.hw + 0.5f || std::abs(dy * r.u.x - dx * r.u.y) > r.hh + 0.5f) continue;
        sum += map[index(x, y)], ++count;
      }
    if (!count || sum / static_cast<float>(count) < kLineScore) continue;
    const float grow = 4 * r.hw * r.hh * kGrow / (4 * (r.hw + r.hh));
    r.hw += grow, r.hh += grow;
    out.push_back(r);
  }
  return out;
}

// The part of the picture inside the rectangle, upright and kReadHeight high.
Image cut_out(const Image& in, const Rect& r) {
  const int w = std::clamp(static_cast<int>(std::ceil(r.hw / std::max(r.hh, 0.5f) * kReadHeight)), 8, kMaxReadWidth);
  Image out{w, kReadHeight, std::vector<uint8_t>(static_cast<size_t>(w) * kReadHeight)};
  // several samples per pixel when the line is made smaller
  const float step_x = 2 * r.hw / static_cast<float>(w), step_y = 2 * r.hh / kReadHeight;
  const int fine = std::clamp(static_cast<int>(std::ceil(std::max(step_x, step_y))), 1, 4);
  auto sample = [&](Point p) {
    const float x = std::clamp(p.x - 0.5f, 0.f, static_cast<float>(in.w - 1)), y = std::clamp(p.y - 0.5f, 0.f, static_cast<float>(in.h - 1));
    const int x0 = static_cast<int>(x), y0 = static_cast<int>(y), x1 = std::min(x0 + 1, in.w - 1), y1 = std::min(y0 + 1, in.h - 1);
    const float fx = x - static_cast<float>(x0), fy = y - static_cast<float>(y0);
    return (static_cast<float>(in.at(x0, y0)) * (1 - fx) + static_cast<float>(in.at(x1, y0)) * fx) * (1 - fy) +
           (static_cast<float>(in.at(x0, y1)) * (1 - fx) + static_cast<float>(in.at(x1, y1)) * fx) * fy;
  };
  for (int y = 0; y < out.h; ++y)
    for (int x = 0; x < w; ++x) {
      float v = 0;
      for (int j = 0; j < fine; ++j)
        for (int i = 0; i < fine; ++i)
          v += sample(r.at((static_cast<float>(x) + (static_cast<float>(i) + 0.5f) / static_cast<float>(fine)) * step_x - r.hw,
                           (static_cast<float>(y) + (static_cast<float>(j) + 0.5f) / static_cast<float>(fine)) * step_y - r.hh));
      out.px[static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)] = static_cast<uint8_t>(v / static_cast<float>(fine * fine) + 0.5f);
    }
  return out;
}

// Three equal colour channels from -1 to 1, as both networks expect.
std::vector<float> tensor(const Image& in) {
  std::vector<float> t(in.px.size() * 3);
  for (size_t i = 0; i < in.px.size(); ++i) t[i] = t[i + in.px.size()] = t[i + 2 * in.px.size()] = static_cast<float>(in.px[i]) / 127.5f - 1;
  return t;
}

float height_of(const Ocr::Line& l) { return std::hypot(l.box[6] - l.box[0], l.box[7] - l.box[1]); }
float width_of(const Ocr::Line& l) { return std::hypot(l.box[2] - l.box[0], l.box[3] - l.box[1]); }

}  // namespace

struct Ocr::Net {
  Ort::Env env{ORT_LOGGING_LEVEL_ERROR, "synapse-ocr"};
  Ort::SessionOptions options;
  std::unique_ptr<Ort::Session> find, recognise;
  std::vector<std::string> letters;  // by class; 0 = nothing

  // Runs a network on a picture; `use` gets the result and its shape.
  template <class F>
  void run(Ort::Session& s, const Image& img, F use) {
    auto data = tensor(img);
    const int64_t shape[] = {1, 3, img.h, img.w};
    auto memory = Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);
    auto input = Ort::Value::CreateTensor<float>(memory, data.data(), data.size(), shape, 4);
    Ort::AllocatorWithDefaultOptions alloc;
    const auto in = s.GetInputNameAllocated(0, alloc), out = s.GetOutputNameAllocated(0, alloc);
    const char *in_name = in.get(), *out_name = out.get();
    auto result = s.Run(Ort::RunOptions{nullptr}, &in_name, &input, 1, &out_name, 1);
    use(result[0].GetTensorData<float>(), result[0].GetTensorTypeAndShapeInfo().GetShape());
  }

  std::vector<Rect> lines(const Image& img) {
    const float scale = std::min(1.f, static_cast<float>(kDetSide) / static_cast<float>(std::max(img.w, img.h)));
    auto side = [&](int v) { return std::max(1, static_cast<int>(std::lround(static_cast<float>(v) * scale / 32))) * 32; };
    const Image small = resize(img, side(img.w), side(img.h));
    std::vector<Rect> found;
    run(*find, small, [&](const float* map, const std::vector<int64_t>& shape) {
      if (shape.size() != 4 || shape[2] != small.h || shape[3] != small.w) throw std::runtime_error("unexpected result of the text recognition");
      found = find_rects(map, small.w, small.h);
    });
    // Back to the size of the picture. Width and height were scaled by nearly the same factor.
    const float fx = static_cast<float>(img.w) / static_cast<float>(small.w), fy = static_cast<float>(img.h) / static_cast<float>(small.h);
    for (auto& r : found) {
      const Point along{r.u.x * fx, r.u.y * fy};
      const float len = std::hypot(along.x, along.y);
      r.c = {(r.c.x + 0.5f) * fx, (r.c.y + 0.5f) * fy};
      r.hw *= len;
      r.hh *= std::hypot(r.u.y * fx, r.u.x * fy);
      r.u = {along.x / len, along.y / len};
    }
    return found;
  }

  Line read(const Image& img, const Rect& r) {
    Line line;
    const Image strip = cut_out(img, r);
    run(*recognise, strip, [&](const float* p, const std::vector<int64_t>& shape) {
      if (shape.size() != 3 || shape[2] != static_cast<int64_t>(letters.size())) throw std::runtime_error("unexpected result of the text recognition");
      const int64_t steps = shape[1], classes = shape[2];
      float sure = 0;
      int read = 0;
      int64_t before = 0;
      float word_from = 0;
      int word_start = 0;
      bool in_word = false;
      auto end_word = [&](float x) {
        if (in_word) line.words.push_back({word_start, static_cast<int>(line.text.size()), word_from, x});
        in_word = false;
      };
      const float width = static_cast<float>(steps);
      float last = 0;
      for (int64_t t = 0; t < steps; ++t, p += classes) {
        const int64_t best = std::max_element(p, p + classes) - p;
        const bool letter = best != 0 && best != before;
        before = best;
        if (!letter) continue;
        sure += p[best], ++read;
        const float x = (static_cast<float>(t) + 0.5f) / width;
        const std::string& s = letters[static_cast<size_t>(best)];
        if (s == " ") {
          end_word((last + x) / 2);
        } else {
          if (!in_word) word_start = static_cast<int>(line.text.size()), word_from = line.words.empty() ? 0 : (last + x) / 2, in_word = true;
        }
        line.text += s;
        last = x;
      }
      end_word(1);
      line.confidence = read ? sure / static_cast<float>(read) : 0;
    });
    const Point corner[] = {r.at(-r.hw, -r.hh), r.at(r.hw, -r.hh), r.at(r.hw, r.hh), r.at(-r.hw, r.hh)};
    for (size_t i = 0; i < 4; ++i) line.box[i * 2] = corner[i].x, line.box[i * 2 + 1] = corner[i].y;
    return line;
  }

  // How well a few of the longest lines can be read.
  float try_reading(const Image& img, std::vector<Rect> rects) {
    std::sort(rects.begin(), rects.end(), [](const Rect& a, const Rect& b) { return a.hw > b.hw; });
    rects.resize(std::min<size_t>(rects.size(), 5));
    float sum = 0;
    for (const auto& r : rects) {
      const Line l = read(img, r);
      if (l.text.size() > 3) sum += l.confidence;
    }
    return rects.empty() ? 0 : sum / static_cast<float>(rects.size());
  }
};

Ocr::Ocr(const std::filesystem::path& dir, int threads) : net_(std::make_unique<Net>()) {
  net_->options.SetIntraOpNumThreads(threads);
  net_->options.SetInterOpNumThreads(1);
  net_->options.DisableCpuMemArena();  // pages have all kinds of sizes: it would only grow
  net_->options.DisableMemPattern();
  net_->options.AddConfigEntry("session.intra_op.allow_spinning", "0");  // waiting threads sleep
  net_->find = std::make_unique<Ort::Session>(net_->env, (dir / "det.onnx").c_str(), net_->options);
  net_->recognise = std::make_unique<Ort::Session>(net_->env, (dir / "rec.onnx").c_str(), net_->options);

  Ort::AllocatorWithDefaultOptions alloc;
  const auto list = net_->recognise->GetModelMetadata().LookupCustomMetadataMapAllocated("character", alloc);
  if (!list) throw std::runtime_error("the text recognition has no list of letters");
  net_->letters.push_back("");
  std::string letter;
  for (const char* c = list.get(); *c; ++c) {
    if (*c == '\n') net_->letters.push_back(std::move(letter)), letter.clear();
    else if (*c != '\r') letter += *c;
  }
  if (!letter.empty()) net_->letters.push_back(letter);
  net_->letters.push_back(" ");
}

Ocr::~Ocr() = default;

std::vector<Ocr::Line> Ocr::read(const std::vector<uint8_t>& gray, int width, int height, const std::atomic<bool>& cancel) {
  if (width <= 0 || height <= 0 || gray.size() != static_cast<size_t>(width) * static_cast<size_t>(height)) throw std::invalid_argument("size of the picture");
  Image img{width, height, gray};
  auto rects = net_->lines(img);
  if (rects.empty() || cancel) return {};

  // A page may have been scanned lying on its side or upside down.
  int turned = 0;
  const auto tall = std::count_if(rects.begin(), rects.end(), [](const Rect& r) { return r.hh > r.hw * 1.5f; });
  const bool sideways = tall * 2 > static_cast<std::ptrdiff_t>(rects.size());
  const float upright = sideways ? 0 : net_->try_reading(img, rects);
  if (sideways || upright < 0.75f) {
    float best = upright;
    Image kept;
    std::vector<Rect> kept_rects;
    for (int q : sideways ? std::vector<int>{1, 3} : std::vector<int>{2}) {
      if (cancel) return {};
      Image other = turn(img, q);
      auto r = net_->lines(other);
      const float score = net_->try_reading(other, r);
      if (score > best + 0.05f) best = score, turned = q, kept = std::move(other), kept_rects = std::move(r);
    }
    if (turned) img = std::move(kept), rects = std::move(kept_rects);
  }

  std::vector<Line> lines;
  for (const auto& r : rects) {
    if (cancel) return {};
    Line l = net_->read(img, r);
    if (l.confidence >= kReadable && l.text.find_first_not_of(' ') != std::string::npos) lines.push_back(std::move(l));
  }
  sort_reading_order(lines);
  for (auto& l : lines)
    for (size_t i = 0; i < 4; ++i) {
      const Point p = turn_back({l.box[i * 2], l.box[i * 2 + 1]}, turned, width, height);
      l.box[i * 2] = p.x, l.box[i * 2 + 1] = p.y;
    }
  return lines;
}

// ---- reading order ------------------------------------------------------------------

namespace {

struct Item {
  float x0, x1, y0, y1;  // with the slant of the page taken out
  size_t index;
};
using Items = std::vector<Item>;

// Where a blank strip from top to bottom divides the page into columns of running text.
bool split_columns(const Items& items, float height, Items& left, Items& right) {
  if (items.size() < 4) return false;
  Items by_x = items;
  std::sort(by_x.begin(), by_x.end(), [](const Item& a, const Item& b) { return a.x0 < b.x0; });
  auto prose = [&](Items::const_iterator from, Items::const_iterator to) {
    std::vector<float> widths;
    for (auto it = from; it != to; ++it) widths.push_back(it->x1 - it->x0);
    std::nth_element(widths.begin(), widths.begin() + static_cast<std::ptrdiff_t>(widths.size() / 2), widths.end());
    return widths[widths.size() / 2] > 7 * height;  // narrower ones are the cells of a table: read those row by row
  };
  float reach = by_x[0].x1;
  for (size_t i = 1; i < by_x.size(); ++i) {
    const auto mid = by_x.cbegin() + static_cast<std::ptrdiff_t>(i);
    if (by_x[i].x0 - reach > 0.5f * height && i >= 2 && by_x.size() - i >= 2 && prose(by_x.cbegin(), mid) && prose(mid, by_x.cend())) {
      left.assign(by_x.cbegin(), mid), right.assign(mid, by_x.cend());
      return true;
    }
    reach = std::max(reach, by_x[i].x1);
  }
  return false;
}

void order(Items items, float height, std::vector<size_t>& out) {
  // rows: lines whose middles are at the same height
  std::sort(items.begin(), items.end(), [](const Item& a, const Item& b) { return a.y0 + a.y1 < b.y0 + b.y1; });
  std::vector<Items> rows;
  for (const Item& i : items) {
    const float mid = (i.y0 + i.y1) / 2;
    if (!rows.empty()) {
      const Item& r = rows.back().front();
      if (mid < r.y0 + (r.y1 - r.y0) * 0.75f && std::abs(mid - (r.y0 + r.y1) / 2) < 0.5f * height) {
        rows.back().push_back(i);
        continue;
      }
    }
    rows.push_back({i});
  }
  auto emit = [&](size_t from, size_t to) {
    for (size_t r = from; r < to; ++r) {
      std::sort(rows[r].begin(), rows[r].end(), [](const Item& a, const Item& b) { return a.x0 < b.x0; });
      for (const Item& i : rows[r]) out.push_back(i.index);
    }
  };
  // The longest run of rows that has columns; a heading or a picture across the page ends it.
  Items left, right;
  for (size_t from = 0; from < rows.size(); ++from) {
    if (rows[from].size() < 2 && !(from + 1 < rows.size() && rows[from + 1].size() > 1)) continue;
    for (size_t to = rows.size(); to > from + 1; --to) {
      Items part;
      for (size_t r = from; r < to; ++r) part.insert(part.end(), rows[r].begin(), rows[r].end());
      if (!split_columns(part, height, left, right)) continue;
      emit(0, from);
      Items rest;
      for (size_t r = to; r < rows.size(); ++r) rest.insert(rest.end(), rows[r].begin(), rows[r].end());
      order(std::move(left), height, out);
      order(std::move(right), height, out);
      if (!rest.empty()) order(std::move(rest), height, out);
      return;
    }
  }
  emit(0, rows.size());
}

}  // namespace

void sort_reading_order(std::vector<Ocr::Line>& lines) {
  if (lines.size() < 2) return;
  std::vector<float> heights, slants;
  for (const auto& l : lines) {
    heights.push_back(height_of(l));
    if (width_of(l) > 5 * height_of(l)) slants.push_back((l.box[3] - l.box[1]) / std::max(1.f, l.box[2] - l.box[0]));
  }
  auto median = [](std::vector<float>& v) {
    if (v.empty()) return 0.f;
    std::nth_element(v.begin(), v.begin() + static_cast<std::ptrdiff_t>(v.size() / 2), v.end());
    return v[v.size() / 2];
  };
  const float height = std::max(1.f, median(heights)), slant = median(slants);
  Items items;
  for (size_t i = 0; i < lines.size(); ++i) {
    const auto& b = lines[i].box;
    const float cx = (b[0] + b[4]) / 2, cy = (b[1] + b[5]) / 2 - slant * cx, w = width_of(lines[i]) / 2, h = height_of(lines[i]) / 2;
    const float sx = cx + slant * (b[1] + b[5]) / 2;
    items.push_back({sx - w, sx + w, cy - h, cy + h, i});
  }
  std::vector<size_t> at;
  order(std::move(items), height, at);
  std::vector<Ocr::Line> sorted;
  sorted.reserve(lines.size());
  for (size_t i : at) sorted.push_back(std::move(lines[i]));
  lines = std::move(sorted);
}

std::string Ocr::running_text(const std::vector<Line>& lines) {
  std::string out;
  const Line* before = nullptr;
  for (const auto& l : lines) {
    const size_t from = l.text.find_first_not_of(' '), to = l.text.find_last_not_of(' ');
    if (from == std::string::npos) continue;
    const std::string text = l.text.substr(from, to - from + 1);
    if (!before) {
      out = text;
    } else {
      const float h = std::max(height_of(l), 1.f), down = (l.box[1] + l.box[7] - before->box[1] - before->box[7]) / 2;
      const bool bullet = text.rfind("- ", 0) == 0 || text.rfind("•", 0) == 0;
      const bool paragraph = down > 1.7f * h || down < -h || bullet || std::abs(height_of(*before) - h) > 0.35f * h;
      const auto first = static_cast<unsigned char>(text[0]);
      const bool lower = (first >= 'a' && first <= 'z') || text.rfind("ä", 0) == 0 || text.rfind("ö", 0) == 0 || text.rfind("ü", 0) == 0;
      const bool hyphen = out.size() > 1 && out.back() == '-' && out[out.size() - 2] != ' ';
      if (hyphen && lower && down < 3 * h) out.pop_back(), out += text;  // also into the next column
      else out += (paragraph ? "\n" : " ") + text;
    }
    before = &l;
  }
  return out;
}
