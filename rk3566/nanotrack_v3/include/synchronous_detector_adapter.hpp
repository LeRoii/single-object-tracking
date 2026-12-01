#pragma once

#include "detector_adapter.hpp"

#include <memory>
#include <optional>
#include <stdexcept>
#include <utility>

namespace nanotrack {

// Replay-only wrapper: finish each detector request before the current frame
// advances. It preserves the existing engine and batch identity, but removes
// worker scheduling from detector availability and result timing.
class SynchronousDetectorAdapter final : public DetectorAdapter {
 public:
  explicit SynchronousDetectorAdapter(std::unique_ptr<DetectorAdapter> delegate)
      : delegate_(std::move(delegate)) {
    if (!delegate_) throw std::invalid_argument("detector delegate must not be null");
  }

  bool available() const override { return delegate_->available(); }
  bool can_submit() const override { return available() && !completed_; }

  void submit(const ImageView& image, const DetectorRequest& request) override {
    if (!can_submit()) throw std::logic_error("synchronous detector is busy or unavailable");
    auto result = delegate_->detect_blocking(image, request);
    if (!result) throw std::runtime_error("synchronous detector returned no result");
    completed_ = std::move(result->batch);
  }

  std::optional<DetectorBatch> poll() override {
    auto result = std::move(completed_);
    completed_.reset();
    return result;
  }

  std::optional<DetectorBlockingResult> detect_blocking(
      const ImageView& image, const DetectorRequest& request) override {
    if (completed_) throw std::logic_error("synchronous detector has an unread result");
    return delegate_->detect_blocking(image, request);
  }

 private:
  std::unique_ptr<DetectorAdapter> delegate_;
  std::optional<DetectorBatch> completed_;
};

}  // namespace nanotrack
