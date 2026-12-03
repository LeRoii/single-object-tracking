#pragma once

#include "long_term_types.hpp"

#include <optional>
#include <chrono>
#include <stdexcept>
#include <thread>

namespace nanotrack {

class DetectorAdapter {
 public:
  virtual ~DetectorAdapter() = default;
  virtual bool available() const = 0;
  virtual bool can_submit() const = 0;
  virtual void submit(const ImageView& image, const DetectorRequest& request) = 0;
  virtual std::optional<DetectorBatch> poll() = 0;
  virtual std::optional<DetectorBlockingResult> detect_blocking(
      const ImageView&, const DetectorRequest&) { return std::nullopt; }
};

// Initialization must wait for a class decision, but inference still runs on
// the adapter worker. Drain an older request before submitting the new frame.
inline std::optional<DetectorBlockingResult> await_initialization_detection(
    DetectorAdapter& detector, const ImageView& image,
    const DetectorRequest& request,
    std::chrono::milliseconds timeout = std::chrono::milliseconds(2000)) {
  if (!detector.available()) return std::nullopt;
  const auto deadline = std::chrono::steady_clock::now() + timeout;
  while (!detector.can_submit()) {
    detector.poll();
    if (!detector.available()) return std::nullopt;
    if (std::chrono::steady_clock::now() >= deadline)
      throw std::runtime_error("detector initialization wait timed out");
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  detector.submit(image, request);
  while (std::chrono::steady_clock::now() < deadline) {
    if (auto batch = detector.poll()) {
      if (batch->purpose == DetectorRequestPurpose::kInitialization &&
          batch->source_frame_id == request.frame_id)
        return DetectorBlockingResult{batch->request_id, std::move(*batch)};
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  throw std::runtime_error("detector initialization inference timed out");
}

class NullDetectorAdapter final : public DetectorAdapter {
 public:
  bool available() const override { return false; }
  bool can_submit() const override { return false; }
  void submit(const ImageView&, const DetectorRequest&) override {}
  std::optional<DetectorBatch> poll() override { return std::nullopt; }
  std::optional<DetectorBlockingResult> detect_blocking(
      const ImageView&, const DetectorRequest&) override { return std::nullopt; }
};

}  // namespace nanotrack
