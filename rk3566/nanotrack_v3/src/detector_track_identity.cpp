#include "detector_track_identity.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace nanotrack {
namespace {
constexpr std::size_t kMaximumTracks = 512;
constexpr std::int64_t kHistoryMs = 1000;
constexpr std::int64_t kFreshMs = 150;
constexpr std::int64_t kRefreshMs = 200;
constexpr double kUnmatchedCost = 0.9;

double overlap(const BBox& a, const BBox& b) {
  const double w = std::max(0.0F, std::min(a.x+a.width, b.x+b.width)-std::max(a.x,b.x));
  const double h = std::max(0.0F, std::min(a.y+a.height,b.y+b.height)-std::max(a.y,b.y));
  const double intersection = w*h;
  return intersection/(a.width*a.height+b.width*b.height-intersection);
}

// Rectangular minimum-cost assignment, with a private unmatched column per
// row. Preserves one-to-one ownership instead of independently choosing the
// closest detection for every track.
std::vector<std::size_t> assignment(const std::vector<std::vector<double>>& cost) {
  const std::size_t n=cost.size(), m=cost.front().size();
  std::vector<double> u(n+1),v(m+1);
  std::vector<std::size_t> p(m+1),way(m+1),result(n,m);
  for (std::size_t i=1;i<=n;++i) {
    p[0]=i;
    std::size_t j0=0;
    std::vector<double> minimum(m+1,std::numeric_limits<double>::infinity());
    std::vector<bool> used(m+1,false);
    do {
      used[j0]=true;
      const auto i0=p[j0];
      double delta=std::numeric_limits<double>::infinity();
      std::size_t j1=0;
      for (std::size_t j=1;j<=m;++j) if (!used[j]) {
        const double current=cost[i0-1][j-1]-u[i0]-v[j];
        if (current<minimum[j]) { minimum[j]=current; way[j]=j0; }
        if (minimum[j]<delta) { delta=minimum[j]; j1=j; }
      }
      for (std::size_t j=0;j<=m;++j) {
        if (used[j]) { u[p[j]]+=delta; v[j]-=delta; }
        else minimum[j]-=delta;
      }
      j0=j1;
    } while (p[j0]!=0);
    do { const auto j1=way[j0]; p[j0]=p[j1]; j0=j1; } while (j0!=0);
  }
  for (std::size_t j=1;j<=m;++j) if(p[j]!=0) result[p[j]-1]=j-1;
  return result;
}
}  // namespace

void DetectorTrackIdentity::reset(FrameSize size, int class_id) {
  *this = DetectorTrackIdentity{};
  size_=size;
  class_id_=class_id;
}

bool DetectorTrackIdentity::valid(const BBox& b) const {
  return std::isfinite(b.x)&&std::isfinite(b.y)&&std::isfinite(b.width)&&
      std::isfinite(b.height)&&b.width>0&&b.height>0&&b.x>=0&&b.y>=0&&
      b.x+b.width<=size_.width+0.01F&&b.y+b.height<=size_.height+0.01F;
}

void DetectorTrackIdentity::observe_accepted(std::uint64_t frame,
                                             std::int64_t timestamp,
                                             const BBox& box) {
  if (class_id_<0 || timestamp<0 || !valid(box) ||
      (!accepted_.empty() && frame<=accepted_.back().frame)) return;
  accepted_.push_back({frame,timestamp,box});
  while (accepted_.size()>32) accepted_.pop_front();
  // A fast detector can return before this same frame has been accepted.
  if (source_frame_ == frame && source_time_ == timestamp) {
    associate_accepted_source(box,timestamp);
  }
}

void DetectorTrackIdentity::associate_accepted_source(const BBox& box,
                                                      std::int64_t timestamp) {
  if (const auto id=match(box,timestamp)) {
    votes_.push_back({timestamp,*id});
    protected_target_ids_.insert(*id);
  }
  for (auto& track:tracks_) {
    if (track.seen!=timestamp) continue;
    const double distance=std::hypot(track.x-box.x-box.width/2,
                                    track.y-box.y-box.height/2);
    const double separation=0.5*(std::hypot(track.width,track.height)+
                                 std::hypot(box.width,box.height));
    if (distance<=separation) {
      // Preserve every plausible target ID, including ambiguous associations.
      // A later false recovery must not blacklist the previously seen target.
      protected_target_ids_.insert(track.id);
    } else if (track.identity_consistent) {
      auto& history=track.separated_sightings;
      if (history.empty() || history.back()!=timestamp) history.push_back(timestamp);
      while(history.size()>32 ||
            (!history.empty() && timestamp-history.front()>kHistoryMs)) history.pop_front();
    }
  }
}

bool DetectorTrackIdentity::ingest(const DetectorBatch& batch, std::int64_t now) {
  if (class_id_<0 || now<0 || batch.source_timestamp_ms<0 || batch.source_timestamp_ms>now ||
      now-batch.source_timestamp_ms>kFreshMs ||
      (source_frame_ && batch.source_frame_id<=*source_frame_) ||
      (source_time_ && batch.source_timestamp_ms<=*source_time_)) return false;
  std::vector<BBox> detections;
  for (const auto& candidate:batch.candidates) {
    if (candidate.class_id==class_id_ && valid(candidate.bbox) &&
        std::isfinite(candidate.confidence) && candidate.confidence>=0.25F &&
        candidate.confidence<=1) detections.push_back(candidate.bbox);
  }
  // An incomplete association would invent ownership. Discard identity
  // evidence on resource overflow, preserving the ordinary recovery path.
  if (detections.size()>kMaximumTracks) {
    tracks_.clear(); votes_.clear(); foreign_ids_.clear(); protected_target_ids_.clear();
    source_frame_=batch.source_frame_id; source_time_=batch.source_timestamp_ms;
    return false;
  }
  const auto time=batch.source_timestamp_ms;
  tracks_.erase(std::remove_if(tracks_.begin(),tracks_.end(),[&](const Track& t) {
    return time-t.seen>1000;
  }),tracks_.end());
  for (auto it=protected_target_ids_.begin();it!=protected_target_ids_.end();) {
    const auto id=*it;
    if (std::none_of(tracks_.begin(),tracks_.end(),[&](const Track& t) {return t.id==id;})) {
      it=protected_target_ids_.erase(it);
    } else ++it;
  }
  for (auto& t:tracks_) {
    const double dt=(time-t.timestamp)*0.03;
    t.x+=dt*t.vx; t.y+=dt*t.vy;
    t.p00+=2*dt*t.p01+dt*dt*t.p11+0.01*dt*dt*dt*dt;
    t.p01+=dt*t.p11+0.02*dt*dt*dt;
    t.p11+=0.04*dt*dt;
    t.timestamp=time;
    while(!t.sightings.empty() && time-t.sightings.front()>kHistoryMs) t.sightings.pop_front();
    while(!t.separated_sightings.empty() && time-t.separated_sightings.front()>kHistoryMs)
      t.separated_sightings.pop_front();
  }
  std::vector<bool> used(detections.size(),false);
  if (!tracks_.empty() && !detections.empty()) {
    std::vector<std::vector<double>> costs(tracks_.size(),
        std::vector<double>(detections.size()+tracks_.size(),kUnmatchedCost));
    for (std::size_t i=0;i<tracks_.size();++i) {
      const auto& t=tracks_[i];
      const BBox a{float(t.x-t.width/2),float(t.y-t.height/2),t.width,t.height};
      for (std::size_t j=0;j<detections.size();++j) {
        const auto& b=detections[j];
        const double distance=std::hypot(t.x-b.x-b.width/2,t.y-b.y-b.height/2)/
            std::hypot(t.width,t.height);
        const double area=std::abs(std::log((t.width*t.height)/(b.width*b.height)));
        costs[i][j]=distance<=0.75 && area<=std::log(2.5)
            ? distance+0.25*(1-overlap(a,b)) : 100000;
      }
    }
    const auto selected=assignment(costs);
    for (std::size_t i=0;i<tracks_.size();++i) {
      const auto j=selected[i];
      if (j>=detections.size() || costs[i][j]>=kUnmatchedCost) continue;
      auto& t=tracks_[i]; const auto& b=detections[j];
      // A long missing interval cannot prove continued identity even if a
      // newly appearing object happens to fit the old position prediction.
      if (time-t.seen>500) t.identity_consistent=false;
      // A crossing or near tie can exchange track IDs. Such an ID may keep
      // tracking geometry, but must never subsequently blacklist an object.
      for (std::size_t other=0;other<detections.size();++other) {
        if(other!=j && costs[i][other]-costs[i][j]<0.1) t.identity_consistent=false;
      }
      for (std::size_t other=0;other<tracks_.size();++other) {
        if(other!=i && costs[other][j]-costs[i][j]<0.1) t.identity_consistent=false;
      }
      const double k0=t.p00/(t.p00+4), k1=t.p01/(t.p00+4);
      const double dx=b.x+b.width/2-t.x,dy=b.y+b.height/2-t.y;
      t.x+=k0*dx; t.y+=k0*dy; t.vx+=k1*dx; t.vy+=k1*dy;
      t.p11-=k1*t.p01; t.p00*=1-k0; t.p01*=1-k0;
      t.width=0.8F*b.width+0.2F*t.width; t.height=0.8F*b.height+0.2F*t.height;
      t.seen=time; t.sightings.push_back(time); used[j]=true;
    }
  }
  for (std::size_t j=0;j<detections.size();++j) if(!used[j]) {
    if (tracks_.size()>=kMaximumTracks) {
      tracks_.clear(); votes_.clear(); foreign_ids_.clear(); protected_target_ids_.clear(); break;
    }
    const auto& b=detections[j];
    Track t{};t.id=next_id_++;t.x=b.x+b.width/2;t.y=b.y+b.height/2;
    t.width=b.width;t.height=b.height;t.timestamp=time;t.seen=time;t.sightings.push_back(time);
    tracks_.push_back(std::move(t));
  }
  source_time_=time; source_frame_=batch.source_frame_id;
  const auto observed=std::find_if(accepted_.begin(),accepted_.end(),[&](const Accepted& a) {
    return a.frame==batch.source_frame_id;
  });
  if (observed!=accepted_.end()) associate_accepted_source(observed->box,time);
  while(!votes_.empty() && time-votes_.front().timestamp>kHistoryMs) votes_.pop_front();
  return true;
}

std::optional<std::uint64_t> DetectorTrackIdentity::match(const BBox& box,
                                                         std::int64_t time) const {
  if (!valid(box) || !source_time_ || time<*source_time_ || time-*source_time_>kFreshMs) return {};
  double best=std::numeric_limits<double>::infinity(),second=best;
  std::optional<std::uint64_t> id;
  for (const auto& t:tracks_) {
    if(t.seen!=*source_time_) continue;
    const double dt=(time-t.timestamp)*0.03;
    const double distance=std::hypot(t.x+dt*t.vx-box.x-box.width/2,
        t.y+dt*t.vy-box.y-box.height/2)/std::hypot(box.width,box.height);
    if(distance<best) {
      second=best;best=distance;
      id=t.identity_consistent ? std::optional<std::uint64_t>(t.id) : std::nullopt;
    }
    else if(distance<second) second=distance;
  }
  return best<=0.5 && second-best>0.15 ? id : std::nullopt;
}

void DetectorTrackIdentity::begin_search(std::int64_t timestamp) {
  foreign_ids_.clear();
  std::set<std::uint64_t> target_ids;
  std::size_t votes=0;
  for (const auto& vote:votes_) if(timestamp>=vote.timestamp && timestamp-vote.timestamp<=kHistoryMs) {
    target_ids.insert(vote.id);++votes;
  }
  for (const auto& t:tracks_) {
    const auto recent=std::count_if(t.sightings.begin(),t.sightings.end(),[&](auto time) {
      return timestamp>=time && timestamp-time<=kHistoryMs;
    });
    // This freezes historical identities, not current observations. The
    // current-frame veto below still requires a fresh observed detection.
    // Local blocking probes can cancel an in-flight full-frame refresh just
    // before loss; that gap must not erase established neighbor identities.
    const auto separated=std::count_if(t.separated_sightings.begin(),
        t.separated_sightings.end(),[&](auto time) {
          return timestamp>=time && timestamp-time<=kHistoryMs;
        });
    // An ambiguous target ID does not invalidate independent evidence that
    // another continuously associated object was separate from that target.
    if((votes>=2 || separated>=3) && t.identity_consistent && recent>=3 && timestamp>=t.seen &&
        timestamp-t.seen<=kHistoryMs && !target_ids.count(t.id) &&
        !protected_target_ids_.count(t.id)) {
      foreign_ids_.insert(t.id);
    }
  }
}

void DetectorTrackIdentity::end_search() { foreign_ids_.clear(); }

bool DetectorTrackIdentity::should_request(std::int64_t timestamp) const {
  return class_id_>=0 && timestamp>=0 &&
      (!requested_time_ || timestamp-*requested_time_>=kRefreshMs);
}

std::size_t DetectorTrackIdentity::consistent_count() const {
  return std::count_if(tracks_.begin(),tracks_.end(),[](const Track& t) {
    return t.identity_consistent;
  });
}

std::optional<std::uint64_t> DetectorTrackIdentity::foreign_track(const BBox& box,
                                                                std::int64_t timestamp) const {
  const auto id=match(box,timestamp);
  return id && foreign_ids_.count(*id) ? id : std::nullopt;
}

}  // namespace nanotrack
