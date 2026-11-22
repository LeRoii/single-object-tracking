// Offline identity hypothesis probe. A current candidate becomes the template;
// the search image and crop center come from a previously accepted observation.
// No ground truth is loaded here and no controller state is changed.
#include "nanotrack_v3.hpp"

#include <opencv2/videoio.hpp>

#include <cmath>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>

namespace {
cv::Mat read_frame(cv::VideoCapture& video, int frame_id) {
  if (frame_id < 0 || !video.set(cv::CAP_PROP_POS_FRAMES, frame_id)) {
    throw std::runtime_error("cannot seek to requested frame");
  }
  cv::Mat frame;
  if (!video.read(frame) || frame.empty() ||
      std::abs(video.get(cv::CAP_PROP_POS_FRAMES) - (frame_id + 1)) > 0.01) {
    throw std::runtime_error("cannot decode requested frame " + std::to_string(frame_id));
  }
  return frame;
}
}  // namespace

int main(int argc, char** argv) {
  if (argc != 5) {
    std::cerr << "Usage: nanotrack_reverse_probe MODEL_DIR VIDEO JOBS OUTPUT_CSV\n"
                 "Each job: id candidate_frame x y w h reference_frame x y w h\n";
    return 2;
  }
  try {
    std::ifstream jobs(argv[3]);
    if (!jobs) throw std::runtime_error("cannot open jobs");
    cv::VideoCapture video(argv[2]);
    if (!video.isOpened()) throw std::runtime_error("cannot open video");
    nanotrack::NanoTrackV3 tracker(argv[1]);
    std::ofstream output(argv[4]);
    if (!output) throw std::runtime_error("cannot open output");
    output << "id,candidate_frame,reference_frame,search_scale,decoded,x,y,width,height,"
              "center_px,center_diagonals,raw_score,psr,apce,peak_margin\n"
           << std::fixed << std::setprecision(6);
    std::size_t count = 0;
    std::string line;
    while (std::getline(jobs, line)) {
      if (line.empty() || line.front() == '#') continue;
      std::istringstream row(line);
      std::string id, extra;
      int candidate_frame = -1, reference_frame = -1;
      nanotrack::BBox candidate{}, reference{};
      if (!(row >> id >> candidate_frame >> candidate.x >> candidate.y >> candidate.width >>
            candidate.height >> reference_frame >> reference.x >> reference.y >>
            reference.width >> reference.height) || row >> extra ||
          id.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-") !=
              std::string::npos || reference_frame < 0 || candidate_frame <= reference_frame) {
        throw std::runtime_error("invalid job at record " + std::to_string(count));
      }
      const auto candidate_image = read_frame(video, candidate_frame);
      const auto reference_image = read_frame(video, reference_frame);
      nanotrack::validate_bbox(reference, reference_image.cols, reference_image.rows);
      tracker.initialize(candidate_image, candidate);
      // Restore the reference geometry solely for dimension constraints in infer.
      // This does not replace the candidate's freshly extracted template.
      tracker.commit_bbox(reference);
      const nanotrack::ImageView view{reference_image.data, reference_image.cols,
          reference_image.rows, reference_image.step, reference_image.channels()};
      for (const float scale : {1.0F, 2.0F}) {
        nanotrack::SearchPlan plan;
        plan.frame_id = static_cast<std::uint64_t>(reference_frame);
        plan.timestamp_ms = reference_frame * 1000LL / 30;
        plan.predicted_bbox = reference;
        plan.search_scale = scale;
        plan.template_run_mode = nanotrack::TemplateRunMode::kRecentOnly;
        nanotrack::TemplateHeadExecution heads;
        const auto observations = tracker.infer(view, plan, heads);
        output << id << ',' << candidate_frame << ',' << reference_frame << ',' << scale;
        if (observations.empty()) {
          output << ",0,,,,,,,,,,\n";
        } else {
          const auto& observation = observations.front();
          const auto& b = observation.bbox;
          const auto& m = observation.metrics;
          const float distance = std::hypot(b.x + b.width / 2 - reference.x - reference.width / 2,
              b.y + b.height / 2 - reference.y - reference.height / 2);
          output << ",1," << b.x << ',' << b.y << ',' << b.width << ',' << b.height << ','
                 << distance << ',' << distance / std::hypot(reference.width, reference.height)
                 << ',' << m.raw_score << ',' << m.psr << ',' << m.apce << ',' << m.peak_margin << '\n';
        }
      }
      output.flush();
      if (!output) throw std::runtime_error("cannot write output");
      ++count;
    }
    if (jobs.bad() || count == 0) throw std::runtime_error("empty or unreadable jobs");
    std::cout << "jobs=" << count << " api=" << tracker.api_version()
              << " driver=" << tracker.driver_version() << '\n';
  } catch (const std::exception& error) {
    std::cerr << "ERROR: " << error.what() << '\n';
    return 1;
  }
  return 0;
}
