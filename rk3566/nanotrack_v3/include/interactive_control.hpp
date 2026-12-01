#pragma once

#include "long_term_types.hpp"

#include <cstddef>
#include <optional>
#include <vector>

namespace nanotrack {

inline constexpr int kInteractiveWindowWidth = 1280;
inline constexpr int kInteractiveWindowHeight = 720;

enum class InteractiveCommand {
  kNone,
  kStep,
  kTogglePlayback,
  kToggleView,
  kSelectRoi,
  kQuit,
};

enum class RoiMouseEvent { kDown, kMove, kUp };

struct InteractiveRect {
  int x = 0;
  int y = 0;
  int width = 0;
  int height = 0;
};

struct InteractiveClickPoint { int x = 0; int y = 0; };

struct InteractiveClickTarget {
  BBox bbox{};
  std::optional<std::size_t> candidate_index;
};

InteractiveRect interactive_image_rect(int source_width, int source_height,
                                       int display_width, int display_height);
std::optional<InteractiveClickPoint> map_interactive_click(
    int x, int y, int source_width, int source_height,
    int display_width, int display_height);
InteractiveClickTarget choose_interactive_click_target(
    InteractiveClickPoint point, FrameSize frame,
    const std::vector<DetectorCandidate>& candidates,
    std::size_t class_count, int fallback_width, int fallback_height);
BBox minimum_detector_tracking_bbox(BBox detector_bbox, FrameSize frame,
                                    int min_width, int min_height);

class InteractiveRoiSelection {
 public:
  InteractiveRoiSelection(int frame_width, int frame_height);

  void handle_mouse(RoiMouseEvent event, int x, int y);
  void handle_key(int key);
  std::optional<InteractiveRect> current_rect() const;
  const std::optional<InteractiveRect>& confirmed_rect() const {
    return confirmed_rect_;
  }
  bool cancelled() const { return cancelled_; }
  bool finished() const { return cancelled_ || confirmed_rect_.has_value(); }

 private:
  int clamp_x(int x) const;
  int clamp_y(int y) const;

  int frame_width_ = 0;
  int frame_height_ = 0;
  int anchor_x_ = 0;
  int anchor_y_ = 0;
  int cursor_x_ = 0;
  int cursor_y_ = 0;
  bool has_anchor_ = false;
  bool dragging_ = false;
  bool cancelled_ = false;
  std::optional<InteractiveRect> confirmed_rect_;
};

InteractiveCommand decode_interactive_key(int key);
const char* to_string(InteractiveCommand command);
bool interactive_window_visible(double property_value);

class InteractivePlayback {
 public:
  bool handle_key(int key);
  void pause() { playing_ = false; }
  bool playing() const { return playing_; }
  bool selection_requested() const { return selection_requested_; }
  bool take_selection_request();
  bool quit_requested() const { return quit_requested_; }

 private:
  bool playing_ = false;
  bool selection_requested_ = false;
  bool quit_requested_ = false;
};

}  // namespace nanotrack
