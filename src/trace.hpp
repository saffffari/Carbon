#pragma once
// CARBON_TRACE=1 prints how long the named steps of a document change take,
// and every frame that misses a 120 Hz budget, so "it feels slow" becomes a
// number with a name. Off (the default) a Trace costs one predictable branch.
#include <chrono>
#include <cstdio>
#include <cstdlib>

namespace photon {

inline bool trace_on() {
    static const bool on = std::getenv("CARBON_TRACE") != nullptr;
    return on;
}

struct Trace {
    using Clock = std::chrono::steady_clock;
    const char* what;
    double floor_ms; // print only at or above this
    Clock::time_point t0;
    explicit Trace(const char* w, double floor = 0.0)
        : what(w), floor_ms(floor), t0(trace_on() ? Clock::now() : Clock::time_point{}) {}
    double ms() const { return std::chrono::duration<double, std::milli>(Clock::now() - t0).count(); }
    ~Trace() {
        if (!trace_on()) return;
        const double t = ms();
        if (t >= floor_ms) std::fprintf(stderr, "[trace] %-30s %9.2f ms\n", what, t);
    }
    Trace(const Trace&) = delete;
    Trace& operator=(const Trace&) = delete;
};

} // namespace photon
