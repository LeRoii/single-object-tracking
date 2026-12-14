#include "yolo_detector_adapter.hpp"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <ctime>
#ifdef __linux__
#include <pthread.h>
#include <sched.h>
#include <sys/syscall.h>
#include <unistd.h>
#endif
#include <cmath>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <utility>

namespace nanotrack {
namespace {
using Clock = std::chrono::steady_clock;

double elapsed_ms(Clock::time_point start, Clock::time_point end) {
  return std::chrono::duration<double, std::milli>(end - start).count();
}

double thread_cpu_ms() {
#ifdef CLOCK_THREAD_CPUTIME_ID
  timespec ts{};
  if (clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts) == 0)
    return ts.tv_sec * 1000.0 + ts.tv_nsec * 1e-6;
#endif
  return -1;
}

long thread_id() {
#ifdef __linux__
  return syscall(SYS_gettid);
#else
  return -1;
#endif
}

int current_cpu() {
#ifdef __linux__
  return sched_getcpu();
#else
  return -1;
#endif
}

void configure_worker(const DetectorWorkerOptions& options) {
  if (options.cpus.empty() && !options.trace) return;
  int error = 0;
#ifdef __linux__
  pthread_setname_np(pthread_self(), "sot-detector");
  if (!options.cpus.empty()) {
    cpu_set_t mask;
    CPU_ZERO(&mask);
    for (int cpu : options.cpus) {
      if (cpu < 0 || cpu >= CPU_SETSIZE) {
        error = EINVAL;
        break;
      }
      CPU_SET(cpu, &mask);
    }
    if (!error && sched_setaffinity(0, sizeof(mask), &mask) != 0) error = errno;
  }
#else
  if (!options.cpus.empty()) error = ENOTSUP;
#endif
  std::fprintf(stderr, "AI_DET_WORKER tid=%ld requested_cpus=%zu cpu=%d affinity_error=%d\n",
               thread_id(), options.cpus.size(), current_cpu(), error);
}
}  // namespace

ImageView YoloDetectorAdapter::OwnedWork::view() const {
  return ImageView{pixels.data(), width, height,
                   static_cast<std::size_t>(width) *
                       static_cast<std::size_t>(channels),
                   channels};
}

YoloDetectorAdapter::YoloDetectorAdapter(
    std::unique_ptr<DetectorEngine> engine, DetectorWorkerOptions options)
    : options_(std::move(options)),
      engine_(std::move(engine)),
      roi_engine_(dynamic_cast<RoiDetectorEngine*>(engine_.get())) {
  if (!engine_) throw std::invalid_argument("detector engine must not be null");
  worker_ = std::thread(&YoloDetectorAdapter::worker_loop, this);
}

YoloDetectorAdapter::~YoloDetectorAdapter() {
  {
    std::unique_lock<std::mutex> lock(mutex_);
    stopping_ = true;
    pending_.reset();
    changed_.notify_all();
    // Waiters must leave before their condition variable and mutex are destroyed.
    changed_.wait(lock, [&] { return blocking_callers_ == 0; });
  }
  if (worker_.joinable()) worker_.join();
}

bool YoloDetectorAdapter::available() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return !stopping_ && !disabled_;
}

bool YoloDetectorAdapter::can_submit_locked() const {
  return !stopping_ && !disabled_ && !pending_error_ && !pending_ &&
         !in_flight_ && !completed_ && !initialization_exclusive_;
}

YoloDetectorAdapter::RequestIdentity YoloDetectorAdapter::next_identity_locked(
    RequestKind kind) {
  if (next_request_id_ == 0) {
    throw std::overflow_error("detector request ID exhausted");
  }
  return RequestIdentity{next_request_id_++, kind};
}

bool YoloDetectorAdapter::can_submit() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return can_submit_locked();
}

namespace {
DetectorCropView input_view(const ImageView& image, const DetectorRequest& request,
                            bool crop_only) {
  if (image.data == nullptr || image.width <= 0 || image.height <= 0 ||
      image.channels != 3) {
    throw std::invalid_argument("detector input must be a valid BGR8 image");
  }
  const std::size_t width = static_cast<std::size_t>(image.width);
  const std::size_t height = static_cast<std::size_t>(image.height);
  const std::size_t channels = static_cast<std::size_t>(image.channels);
  if (width > std::numeric_limits<std::size_t>::max() / channels) {
    throw std::overflow_error("detector input row size overflows");
  }
  const std::size_t row_bytes = width * channels;
  if (image.stride_bytes < row_bytes) {
    throw std::invalid_argument("detector input stride is shorter than a BGR row");
  }
  if (height > std::numeric_limits<std::size_t>::max() / row_bytes) {
    throw std::overflow_error("detector input byte size overflows");
  }
  try {
    validate_bbox(request.roi, image.width, image.height);
  } catch (const std::exception& error) {
    throw std::invalid_argument(std::string("detector request ROI is invalid: ") +
                                error.what());
  }
  if (request.max_candidates == 0) {
    throw std::invalid_argument(
        "detector request max_candidates must be positive");
  }

  if (height > 1 && image.stride_bytes >
      (std::numeric_limits<std::size_t>::max() - row_bytes) / (height - 1)) {
    throw std::overflow_error("detector input stride overflows");
  }
  const FrameSize frame{image.width, image.height};
  if (!crop_only) return {image, frame, 0, 0};

  // Round outwards exactly as the RKNN letterbox transform does.
  const auto& roi = request.roi;
  const int left = static_cast<int>(std::floor(roi.x));
  const int top = static_cast<int>(std::floor(roi.y));
  const int right = std::min(image.width, static_cast<int>(std::ceil(roi.x + roi.width)));
  const int bottom = std::min(image.height, static_cast<int>(std::ceil(roi.y + roi.height)));
  if (right <= left || bottom <= top) {
    throw std::invalid_argument("YOLO request ROI has zero integer area");
  }
  const auto* start = image.data + top * image.stride_bytes + left * channels;
  return {{start, right - left, bottom - top, image.stride_bytes, image.channels},
          frame, left, top};
}
}  // namespace

DetectorEngineResult RoiDetectorEngine::infer(const ImageView& image,
                                               const DetectorRequest& request) {
  return infer_crop(input_view(image, request, true), request);
}

YoloDetectorAdapter::OwnedWork YoloDetectorAdapter::copy_work(
    const ImageView& image,
    const DetectorRequest& request) {
  const auto input = input_view(image, request, roi_engine_ != nullptr);
  const auto& pixels = input.pixels;
  const auto row_bytes = static_cast<std::size_t>(pixels.width) * pixels.channels;
  OwnedWork work;
  work.frame = input.frame;
  work.left = input.left;
  work.top = input.top;
  work.width = pixels.width;
  work.height = pixels.height;
  work.channels = pixels.channels;
  work.request = request;
  work.pixels.swap(spare_pixels_);
  work.pixels.resize(row_bytes * pixels.height);
  for (int row = 0; row < pixels.height; ++row) {
    std::memcpy(work.pixels.data() + row * row_bytes,
                pixels.data + row * pixels.stride_bytes, row_bytes);
  }
  return work;
}

void YoloDetectorAdapter::submit(const ImageView& image,
                                 const DetectorRequest& request) {
  const bool trace = options_.trace;
  const auto start = trace ? Clock::now() : Clock::time_point{};
  const auto cpu_start = trace ? thread_cpu_ms() : 0.0;
  Clock::time_point locked, copied, published;
  std::size_t bytes = 0;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!can_submit_locked()) {
      throw std::logic_error("detector adapter is busy or unavailable");
    }
    if (trace) locked = Clock::now();
    OwnedWork work = copy_work(image, request);
    if (trace) {
      copied = Clock::now();
      bytes = work.pixels.size();
    }
    work.identity = next_identity_locked(RequestKind::kAsync);
    pending_ = std::move(work);
  }
  if (trace) published = Clock::now();
  changed_.notify_all();
  if (trace) {
    const auto end = Clock::now();
    const auto cpu_end = thread_cpu_ms();
    std::fprintf(stderr,
        "AI_DET_SUBMIT frame=%llu tid=%ld cpu=%d bytes=%zu lock_ms=%.3f copy_ms=%.3f "
        "publish_ms=%.3f notify_ms=%.3f total_ms=%.3f thread_cpu_ms=%.3f\n",
        static_cast<unsigned long long>(request.frame_id), thread_id(), current_cpu(), bytes,
        elapsed_ms(start, locked), elapsed_ms(locked, copied), elapsed_ms(copied, published),
        elapsed_ms(published, end),
        elapsed_ms(start, end), cpu_start >= 0 && cpu_end >= 0 ? cpu_end - cpu_start : -1.);
  }
}

std::optional<DetectorBatch> YoloDetectorAdapter::poll() {
  std::exception_ptr error;
  std::optional<DetectorBatch> batch;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    if (initialization_exclusive_) return std::nullopt;
    if (pending_error_ && pending_error_->identity.kind == RequestKind::kAsync) {
      error = pending_error_->error;
      pending_error_.reset();
      changed_.notify_all();
    } else if (completed_ && completed_->identity.kind == RequestKind::kAsync) {
      batch = std::move(completed_->batch);
      completed_.reset();
      changed_.notify_all();
    }
  }
  if (error) std::rethrow_exception(error);
  return batch;
}

std::optional<DetectorBlockingResult> YoloDetectorAdapter::detect_blocking(
    const ImageView& image, const DetectorRequest& request) {
  std::unique_lock<std::mutex> lock(mutex_);
  ++blocking_callers_;
  changed_.notify_all();
  bool owns_initialization = false;
  const auto leave = [&] {
    if (owns_initialization) initialization_exclusive_ = false;
    --blocking_callers_;
    changed_.notify_all();
  };
  try {
    auto result = [&]() -> std::optional<DetectorBlockingResult> {
      changed_.wait(lock, [&] { return stopping_ || !initialization_exclusive_; });
      if (stopping_) return std::nullopt;
      initialization_exclusive_ = true;
      owns_initialization = true;
      if (pending_) spare_pixels_.swap(pending_->pixels);
      pending_.reset();
      changed_.notify_all();
      changed_.wait(lock, [&] { return stopping_ || !in_flight_; });
      if (stopping_) return std::nullopt;
      completed_.reset();
      changed_.notify_all();
      // Quiescing an old request must not hide an unhealthy engine.
      if (pending_error_) {
        auto error = pending_error_->error;
        pending_error_.reset();
        changed_.notify_all();
        std::rethrow_exception(error);
      }
      if (disabled_) return std::nullopt;

      OwnedWork work = copy_work(image, request);
      work.identity = next_identity_locked(RequestKind::kInitialization);
      const RequestIdentity identity = work.identity;
      pending_ = std::move(work);
      changed_.notify_all();
      const auto matches = [&](const RequestIdentity& other) {
        return other.request_id == identity.request_id &&
               other.kind == identity.kind;
      };
      changed_.wait(lock, [&] {
        return stopping_ || (completed_ && matches(completed_->identity)) ||
               (pending_error_ && matches(pending_error_->identity));
      });
      if (stopping_) return std::nullopt;
      if (pending_error_ && matches(pending_error_->identity)) {
        auto error = pending_error_->error;
        pending_error_.reset();
        changed_.notify_all();
        std::rethrow_exception(error);
      }
      DetectorBlockingResult found{identity.request_id, std::move(completed_->batch)};
      completed_.reset();
      changed_.notify_all();
      return found;
    }();
    leave();
    return result;
  } catch (...) {
    leave();
    throw;
  }
}

void YoloDetectorAdapter::worker_loop() {
  configure_worker(options_);
  while (true) {
    OwnedWork work;
    {
      std::unique_lock<std::mutex> lock(mutex_);
      changed_.wait(lock, [&] { return stopping_ || pending_.has_value(); });
      if (stopping_) return;
      work = std::move(*pending_);
      pending_.reset();
      in_flight_ = work.identity;
      changed_.notify_all();
    }

    try {
      const auto begin = options_.trace ? Clock::now() : Clock::time_point{};
      const auto cpu_start = options_.trace ? thread_cpu_ms() : 0.0;
      DetectorEngineResult engine_result = roi_engine_
          ? roi_engine_->infer_crop({work.view(), work.frame, work.left, work.top},
                                    work.request)
          : engine_->infer(work.view(), work.request);
      if (options_.trace) {
        const auto end = Clock::now();
        const auto cpu_end = thread_cpu_ms();
        const auto& timing = engine_result.timing;
        std::fprintf(stderr,
            "AI_DET_INFER frame=%llu cpu=%d wall_ms=%.3f thread_cpu_ms=%.3f "
            "pre_ms=%.3f infer_ms=%.3f post_ms=%.3f\n",
            static_cast<unsigned long long>(work.request.frame_id), current_cpu(),
            elapsed_ms(begin, end), cpu_start >= 0 && cpu_end >= 0 ? cpu_end - cpu_start : -1.,
            timing.preprocess_ms, timing.inference_ms, timing.postprocess_ms);
      }
      DetectorBatch batch;
      batch.source_frame_id = work.request.frame_id;
      batch.source_timestamp_ms = work.request.timestamp_ms;
      batch.generation = work.request.generation;
      batch.request_id = work.identity.request_id;
      batch.purpose = work.request.purpose;
      batch.candidates = std::move(engine_result.candidates);
      batch.raw_candidate_count = engine_result.raw_candidate_count;
      batch.filtered_candidate_count = engine_result.filtered_candidate_count;
      batch.timing = engine_result.timing;
      std::lock_guard<std::mutex> lock(mutex_);
      spare_pixels_.swap(work.pixels);
      in_flight_.reset();
      changed_.notify_all();
      if (stopping_) return;
      completed_ = CompletedWork{work.identity, std::move(batch)};
      changed_.notify_all();
    } catch (...) {
      std::lock_guard<std::mutex> lock(mutex_);
      in_flight_.reset();
      disabled_ = true;
      changed_.notify_all();
      if (stopping_) return;
      pending_error_ = FailedWork{work.identity, std::current_exception()};
      changed_.notify_all();
    }
  }
}

}  // namespace nanotrack
