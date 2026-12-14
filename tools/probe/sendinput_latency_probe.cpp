// SendInput user-mode cost probe (2026-12-14 campaign, TROU 2).
//
// Measures ONLY the cost of the SendInput call itself: the time between the
// call and its return, in the calling thread. That is NOT the latency to the
// photon, NOT the device/USB latency, NOT the game's input sampling latency.
// Those need an external reference (photodiode, 1000 fps camera, hardware
// timestamp) and are out of scope here.
//
// The probe moves the cursor by one pixel and back, alternating directions, so
// the net displacement over 10 000 calls is zero. It is benign by construction:
// no clicks, no buttons, no absolute moves.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <vector>

namespace
{
void SendRelative(int dx)
{
    INPUT input{};
    input.type = INPUT_MOUSE;
    input.mi.dx = dx;
    input.mi.dy = 0;
    input.mi.dwFlags = MOUSEEVENTF_MOVE;
    SendInput(1, &input, sizeof(INPUT));
}

double Percentile(const std::vector<double>& sorted, double p)
{
    if (sorted.empty())
        return 0.0;
    const double clamped = p < 0.0 ? 0.0 : (p > 1.0 ? 1.0 : p);
    size_t rank = static_cast<size_t>(std::ceil(clamped * static_cast<double>(sorted.size())));
    if (rank < 1u)
        rank = 1u;
    const size_t index = rank - 1u;
    return sorted[index < sorted.size() ? index : sorted.size() - 1u];
}
} // namespace

int main(int argc, char** argv)
{
    const int iterations = (argc > 1) ? std::max(1, std::atoi(argv[1])) : 10000;

    LARGE_INTEGER frequency{};
    ::QueryPerformanceFrequency(&frequency);
    if (frequency.QuadPart <= 0)
    {
        std::printf("QueryPerformanceFrequency failed\n");
        return 1;
    }

    // Warm-up: not measured, primes the input stack.
    for (int i = 0; i < 100; ++i)
        SendRelative((i % 2 == 0) ? 1 : -1);

    std::vector<double> samples;
    samples.reserve(static_cast<size_t>(iterations));
    for (int i = 0; i < iterations; ++i)
    {
        LARGE_INTEGER begin{};
        LARGE_INTEGER end{};
        ::QueryPerformanceCounter(&begin);
        SendRelative((i % 2 == 0) ? 1 : -1);
        ::QueryPerformanceCounter(&end);
        samples.push_back(static_cast<double>(end.QuadPart - begin.QuadPart) * 1e6 /
            static_cast<double>(frequency.QuadPart));
    }

    std::sort(samples.begin(), samples.end());
    double sum = 0.0;
    for (double value : samples)
        sum += value;
    const double mean = sum / static_cast<double>(samples.size());
    double variance = 0.0;
    for (double value : samples)
        variance += (value - mean) * (value - mean);
    const double stdev = samples.size() > 1 ? std::sqrt(variance / static_cast<double>(samples.size() - 1)) : 0.0;

    std::printf("sendinput calls=%d mean_us=%.3f stdev_us=%.3f p50_us=%.3f p95_us=%.3f p99_us=%.3f min_us=%.3f max_us=%.3f\n",
        iterations, mean, stdev,
        Percentile(samples, 0.50), Percentile(samples, 0.95), Percentile(samples, 0.99),
        samples.front(), samples.back());
    return 0;
}
