#pragma once

#include "sha256.hpp"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>

namespace road3_rc1 {

inline constexpr char kRoot[] = "/app/road3-rc1";
inline constexpr char kInputDigest[] =
    "c6583cabad554243715bf04523fcdde29cb08482050877a2f75dc7f90b0bf636";

// Only the production entry point chooses the installation directory. The
// offline preflight can verify a copy of the same nine immutable files.
inline void verify_inputs(const std::filesystem::path& root) {
  namespace fs = std::filesystem;
  const auto verify = [](const fs::path& path, const std::string& digest) {
    if (!fs::is_regular_file(path) || fs::canonical(path) != path ||
        nanotrack::sha256_file(path.string()) != digest)
      throw std::runtime_error("Road3-RC1 input mismatch: " + path.string());
  };
  const auto index = root / "config/inputs.sha256";
  verify(index, kInputDigest);
  std::ifstream in(index);
  std::string line;
  std::size_t count = 0;
  while (std::getline(in, line)) {
    if (line.size() <= 66 || line.compare(64, 2, "  ") != 0)
      throw std::runtime_error("invalid Road3-RC1 checksum record");
    verify(root / line.substr(66), line.substr(0, 64));
    ++count;
  }
  if (!in.eof() || in.bad() || count != 9)
    throw std::runtime_error("incomplete Road3-RC1 input verification");
}

// Missing flags get the frozen adapter values. Never let an inherited test
// environment silently turn camera estimation, a second clamp or dumps on.
inline void verify_environment() {
  for (const char* name : {"AI_CONTROL_LIMIT", "AI_CAMERA_MOTION", "AI_CAMERA_WORKER",
                           "AI_CAMERA_FAST_RESIZE", "AI_CAMERA_OVERLAP",
                           "AI_CAMERA_FUSED_PREPROCESS", "AI_CORNER_CAPTURE",
                           "AI_DEBUG_IMAGES", "AI_DETECTOR_TIMING"}) {
    if (const char* value = std::getenv(name); value && std::string(value) != "0")
      throw std::runtime_error(std::string("Road3-RC1 expects 0 for ") + name);
  }
  if (const char* value = std::getenv("AI_DETECTOR_BIG_CORES");
      value && std::string(value) != "1")
    throw std::runtime_error("Road3-RC1 expects AI_DETECTOR_BIG_CORES=1");
  if (std::getenv("AI_DEBUG_DIR"))
    throw std::runtime_error("Road3-RC1 expects AI_DEBUG_DIR to be unset");
}

}  // namespace road3_rc1
