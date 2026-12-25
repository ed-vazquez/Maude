// This file is part of Maude. Distributed under GPL version 2 or later.
#include "../../src/Main/gcSelection.hh"

int main()
{
  using namespace GCProfile;
  Trial grid[] = {
    {{220, 0}, {1, 120, 130}, 10},
    {{8192, 0}, {110, 90, 100}, 50},
    {{65536, 256}, {103, 104, 102}, 30},
    {{65536, 512}, {105, 104, 103}, 20}
  };
  // The first sample is far below every median. Prefer a smaller footprint
  // exactly at the 3% cutoff, without moving that cutoff as we iterate.
  if (&selectProfile(grid) != &grid[2])
    return 1;
  grid[1].peakKiB = grid[2].peakKiB;
  if (&selectProfile(grid) != &grid[1])
    return 2;
  Trial only[] = {{{220, 0}, {0, 50, 51}, 10}};
  return &selectProfile(only) == only ? 0 : 3;
}
