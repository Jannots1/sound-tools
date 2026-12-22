#pragma once
// Spreads a loop over the processor cores. Results never depend on the number of threads as long as
// each index only writes its own outputs, which is how it is used everywhere here.
#include <cstddef>
#include <functional>

namespace epe {

unsigned parallelWorkers();      // threads used, the caller included

// Calls body(begin, end) on pieces of [0, count) of at least `grain` indices. A call made from inside
// a parallel loop simply runs in place. An exception thrown by a body reaches the caller.
void parallelFor(std::size_t count, std::size_t grain, const std::function<void(std::size_t, std::size_t)> &body);

} // namespace epe
