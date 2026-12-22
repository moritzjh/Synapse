// Reads the text of a picture (PGM) on the command line, for scripts/ocr-eval.
//   synapse_ocr <folder with det.onnx and rec.onnx> page.pgm…
// Prints one JSON object per picture: {"text", "ms", "lines"}.
#include <chrono>
#include <fstream>
#include <iostream>
#include <json.hpp>

#include "ocr.hpp"

int main(int argc, char** argv) {
  if (argc < 3) return std::cerr << "usage: synapse_ocr <model folder> page.pgm...\n", 2;
  Ocr ocr(argv[1], 2);
  const std::atomic<bool> cancel{false};
  for (int i = 2; i < argc; ++i) {
    std::ifstream in(argv[i], std::ios::binary);
    std::string magic;
    int w = 0, h = 0, max = 0;
    if (!(in >> magic >> w >> h >> max) || magic != "P5" || max != 255 || w <= 0 || h <= 0 || w > 20000 || h > 20000) return std::cerr << "not a PGM file: " << argv[i] << "\n", 1;
    in.get();
    std::vector<uint8_t> px(static_cast<size_t>(w) * static_cast<size_t>(h));
    in.read(reinterpret_cast<char*>(px.data()), static_cast<std::streamsize>(px.size()));
    const auto start = std::chrono::steady_clock::now();
    const auto lines = ocr.read(px, w, h, cancel);
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
    std::cout << nlohmann::json{{"file", argv[i]}, {"text", Ocr::running_text(lines)}, {"ms", ms}, {"lines", lines.size()}}.dump() << std::endl;
  }
}
