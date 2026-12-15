#pragma once
#include "ArcadeLink.h"

// The shared Arcade ranking (Link 1.4, SPEC §5.7) and PERF-3 first-frame stats, from the vendored Link module: one
// order for every list a user types into, so the same words find the same thing first in Shelf, Find and Box.
namespace Shelf::Rank {
inline constexpr double DefaultHalfLifeDays = ArcadeLink::Rank::DefaultHalfLifeDays;
inline constexpr int MaxEntries = ArcadeLink::Rank::MaxEntries;
inline constexpr double MaxScore = ArcadeLink::Rank::MaxScore;
using ArcadeLink::Rank::Candidate;
using ArcadeLink::Rank::Frecency;
using ArcadeLink::Rank::normalize;
using ArcadeLink::Rank::order;
using ArcadeLink::Rank::tier;
// The keys a Frecency remembers (Link's class keeps them private; its JSON lists them).
QStringList keys(const Frecency &frecency);
} // namespace Shelf::Rank

namespace Shelf {
using FirstFrameStats = ArcadeLink::FirstFrameStats;
} // namespace Shelf
