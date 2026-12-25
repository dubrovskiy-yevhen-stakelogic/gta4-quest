#pragma once
#include <cstdint>

namespace quest_sw_script {

// The first title interval may straddle a relocation. Subtract the full
// pre-cut wall time before counting any of it as work in the new shot.
// A following recorder interval independently confirms the burst.
// The owner serializes calls with the stage-feed mutex.
struct CutBurst {
  int64_t title_cut = 0, title_end = 0;
  void Title(int64_t cut, int64_t start, int64_t end, double cpu) {
    if (cut <= 0 || start <= 0 || end <= start || end < cut || end-cut > 180 ||
        end-start > 100 || !(cpu >= 34 && cpu <= end-start+1)) return;
    const int64_t overlap = start < cut ? cut-start : 0;
    if (cpu-overlap < 25) return;
    title_cut = cut;
    title_end = end;
  }
  bool Recorder(int64_t cut, int64_t start, int64_t end, double cpu) {
    if (cut <= 0 || cut != title_cut || start < cut || end <= start || end-start > 100 ||
        end <= title_end || end-title_end > 110 || end-cut > 250 ||
        !(cpu >= 32 && cpu <= end-start+1)) return false;
    title_cut = title_end = 0;
    return true;
  }
};

}  // namespace quest_sw_script
