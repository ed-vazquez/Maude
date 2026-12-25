// This file is part of Maude. Distributed under GPL version 2 or later.
#ifndef MAUDE_GC_SELECTION_HH
#define MAUDE_GC_SELECTION_HH

#include <algorithm>
#include <cstddef>

namespace GCProfile
{
  struct Setting
  {
    int kib, arenas;
  };

  struct Trial
  {
    Setting s;
    double ms[3];
    long peakKiB;
  };

  // Use a measured median as the reference. An individual fast outlier
  // can be below the entire range of medians and exclude every candidate.
  template<std::size_t N>
  const Trial&
  selectProfile(Trial (&trials)[N])
  {
    static_assert(N > 0, "empty calibration grid");
    for (Trial& t : trials)
      std::sort(t.ms, t.ms + 3);
    const Trial* best = std::min_element(trials, trials + N,
      [](const Trial& a, const Trial& b) { return a.ms[1] < b.ms[1]; });
    const double cutoff = best->ms[1] * 1.03;
    for (const Trial& t : trials)
      if (t.ms[1] <= cutoff && (t.peakKiB < best->peakKiB ||
          (t.peakKiB == best->peakKiB && t.ms[1] < best->ms[1])))
        best = &t;
    return *best;
  }
}
#endif
