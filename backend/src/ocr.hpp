#pragma once

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

// Reads the printed text of a picture (a scanned page, a photo of a slide) with two small neural
// networks (PP-OCRv6 "small"): one finds the lines, the other reads them. Runs on this computer.
class Ocr {
 public:
  struct Word {
    int from, to;    // bytes in Line::text
    float x0, x1;    // where it is along the line, 0 = its left end, 1 = its right end
  };
  struct Line {
    std::string text;
    float confidence = 0;
    float box[8] = {};  // corners in pixels: top left, top right, bottom right, bottom left (as the text runs)
    std::vector<Word> words;
  };

  // `dir` holds det.onnx and rec.onnx. Throws if they cannot be loaded.
  Ocr(const std::filesystem::path& dir, int threads);
  ~Ocr();

  // `gray`: one byte per pixel, 0 = black. Lines come in reading order. Empty if `cancel` became true.
  std::vector<Line> read(const std::vector<uint8_t>& gray, int width, int height, const std::atomic<bool>& cancel);

  // The lines as running text: one line per paragraph, words split at a line end joined again.
  static std::string running_text(const std::vector<Line>& lines);

 private:
  struct Net;
  std::unique_ptr<Net> net_;
};

// Sorts lines into reading order: column by column where a page has columns.
void sort_reading_order(std::vector<Ocr::Line>& lines);
