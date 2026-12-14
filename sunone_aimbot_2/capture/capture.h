#ifndef CAPTURE_H
#define CAPTURE_H

#include <opencv2/opencv.hpp>
#include <array>
#include <atomic>
#include <chrono>
#include <mutex>
#include <condition_variable>
#include <cstdint>
#include <deque>

extern std::atomic<bool> detection_resolution_changed;
extern std::atomic<bool> capture_method_changed;
extern std::atomic<bool> capture_cursor_changed;
extern std::atomic<bool> capture_borders_changed;
extern std::atomic<bool> capture_fps_changed;
extern std::atomic<bool> capture_window_changed;
extern std::deque<cv::Mat> frameQueue;

void captureThread(int CAPTURE_WIDTH, int CAPTURE_HEIGHT);
extern std::atomic<int> screenWidth;
extern std::atomic<int> screenHeight;

extern std::atomic<int> captureFrameCount;
extern std::atomic<int> captureFps;
extern std::chrono::time_point<std::chrono::high_resolution_clock> captureFpsStartTime;

extern std::atomic<uint64_t> captureWinrtPollAttemptsTotal;
extern std::atomic<uint64_t> captureWinrtFramesDrainedTotal;
extern std::atomic<uint64_t> captureWinrtFramesReturnedTotal;
extern std::atomic<uint64_t> captureWinrtEmptyPollsTotal;
extern std::atomic<uint64_t> captureWinrtReadbackMicrosTotal;
extern std::atomic<uint64_t> captureWinrtMapMicrosTotal;
extern std::atomic<uint64_t> captureWinrtPixelCopyMicrosTotal;

extern cv::Mat latestFrame;

extern std::mutex frameMutex;
extern std::condition_variable frameCV;
extern std::atomic<bool> shouldExit;

// P0 capture-latency: SPSC triple-buffer, latest-only (2026-12-14 campaign).
// Single producer (capture thread) / single consumer (latest-frame reader).
// The producer publishes a shallow cv::Mat header into a slot it exclusively
// owns: no pixel copy, no clone, no mutex. Slot ownership is a four-state CAS
// protocol (Free -> Writing -> Ready -> Reading -> Free), so a header is never
// written while another thread copies it. A seqlock is NOT usable here: a
// retrying reader has already touched the refcount of a header that is being
// overwritten, which corrupted the heap (caught by frame_ring_tests).
// The queue cannot grow: a frame that nobody consumed is released and counted
// as dropped the next time the producer publishes (latest-only, by design).
// The legacy deque<cv::Mat>+mutex path is kept untouched and is used when
// AIMBOT_LATEST_FRAME_RING is OFF.
class LatestFrameRing
{
public:
    static constexpr std::size_t kSlots = 3;

    void publish(const cv::Mat& frame)
    {
        if (frame.empty())
            return;
        for (std::size_t attempt = 0; attempt < kSlots; ++attempt)
        {
            const std::size_t index = (writeCursor_ + attempt) % kSlots;
            int expected = static_cast<int>(SlotState::Free);
            if (!states_[index].compare_exchange_strong(
                    expected, static_cast<int>(SlotState::Writing),
                    std::memory_order_acq_rel, std::memory_order_relaxed))
            {
                continue;
            }
            slots_[index] = frame;   // exclusive: no reader can own this slot
            width_.store(frame.cols, std::memory_order_relaxed);
            height_.store(frame.rows, std::memory_order_relaxed);
            states_[index].store(static_cast<int>(SlotState::Ready), std::memory_order_release);

            const int previousReady = readyIndex_.exchange(static_cast<int>(index), std::memory_order_acq_rel);
            if (previousReady >= 0 && previousReady != static_cast<int>(index))
            {
                // The previous frame was still unread: latest-only drops it.
                int expectedReady = static_cast<int>(SlotState::Ready);
                if (states_[previousReady].compare_exchange_strong(
                        expectedReady, static_cast<int>(SlotState::Free),
                        std::memory_order_acq_rel, std::memory_order_relaxed))
                {
                    dropped_.fetch_add(1, std::memory_order_relaxed);
                }
            }
            writeCursor_ = (index + 1) % kSlots;
            published_.fetch_add(1, std::memory_order_relaxed);
            return;
        }
        // All three slots were busy. With a single reader this cannot happen:
        // at most one slot is Reading, one Ready and one Writing at a time.
    }

    // Copy the newest stable header. No pixels are copied.
    bool latest(cv::Mat& out) const
    {
        const int index = readyIndex_.load(std::memory_order_acquire);
        if (index < 0)
            return false;
        int expected = static_cast<int>(SlotState::Ready);
        if (!states_[index].compare_exchange_strong(
                expected, static_cast<int>(SlotState::Reading),
                std::memory_order_acq_rel, std::memory_order_relaxed))
        {
            return false;
        }
        out = slots_[index];
        states_[index].store(static_cast<int>(SlotState::Free), std::memory_order_release);
        return !out.empty();
    }

    bool empty() const { return readyIndex_.load(std::memory_order_acquire) < 0; }

    // Structural: a latest-only ring is never deeper than one frame.
    std::size_t depth() const { return empty() ? 0u : 1u; }

    cv::Size size() const
    {
        if (empty())
            return {};
        return cv::Size(width_.load(std::memory_order_relaxed), height_.load(std::memory_order_relaxed));
    }

    std::uint64_t published() const { return published_.load(std::memory_order_relaxed); }
    std::uint64_t dropped() const { return dropped_.load(std::memory_order_relaxed); }

    void clear()
    {
        readyIndex_.store(-1, std::memory_order_release);
        for (std::size_t i = 0; i < kSlots; ++i)
        {
            int state = states_[i].load(std::memory_order_acquire);
            if (state == static_cast<int>(SlotState::Free))
                continue;
            if (states_[i].compare_exchange_strong(state, static_cast<int>(SlotState::Writing),
                    std::memory_order_acq_rel, std::memory_order_relaxed))
            {
                slots_[i].release();
                states_[i].store(static_cast<int>(SlotState::Free), std::memory_order_release);
            }
        }
    }

private:
    enum class SlotState : int { Free = 0, Writing = 1, Ready = 2, Reading = 3 };

    mutable std::array<cv::Mat, kSlots> slots_;
    mutable std::array<std::atomic<int>, kSlots> states_{ {0, 0, 0} };
    mutable std::atomic<int> readyIndex_{-1};
    mutable std::atomic<int> width_{0};
    mutable std::atomic<int> height_{0};
    std::size_t writeCursor_{0};
    std::atomic<std::uint64_t> published_{0};
    std::atomic<std::uint64_t> dropped_{0};
};

inline LatestFrameRing& captureLatestRing()
{
    static LatestFrameRing ring;
    return ring;
}

inline void PublishLatestFrame(const cv::Mat& frame) { captureLatestRing().publish(frame); }
inline bool TryGetLatestFrame(cv::Mat& out) { return captureLatestRing().latest(out); }

// Structural instrumentation for the frame-ring campaign: these count what the
// capture publish path actually does per frame, so the A/B is a fact and not a
// timing opinion.
extern std::atomic<uint64_t> capturePublishLocks;
extern std::atomic<uint64_t> capturePublishClones;
extern std::atomic<uint64_t> capturePublishCloneBytes;
extern std::atomic<uint64_t> captureLegacyQueueDepthMax;
extern std::atomic<int64_t> captureFrameAgeMicros;

// P0: skip inference when DDA reports no new present (AccumulatedFrames==0
// without a present: mouse-only or metadata-only event, possibly coalesced
// dirty rects). Callers keep the last good frame alive and skip the backend.
inline bool ShouldSkipDdaInference(std::uint32_t accumulatedFrames, bool hasLastPresentTime)
{
    return accumulatedFrames == 0u && !hasLastPresentTime;
}

class IScreenCapture
{
public:
    virtual ~IScreenCapture() {}
    virtual cv::Mat GetNextFrameCpu() = 0;
    bool GetSourceDimensions(int& width, int& height) const
    {
        width = sourceWidth_;
        height = sourceHeight_;
        return width > 0 && height > 0;
    }

protected:
    void SetSourceDimensions(int width, int height)
    {
        sourceWidth_ = width;
        sourceHeight_ = height;
    }

private:
    int sourceWidth_ = 0;
    int sourceHeight_ = 0;
};

#ifdef USE_CUDA
cv::Mat getCurrentDetectionSuppressionMask();
extern std::atomic<uint64_t> captureGpuAttemptsTotal;
extern std::atomic<uint64_t> captureGpuCapturedTotal;
extern std::atomic<uint64_t> captureGpuTimeoutTotal;
extern std::atomic<uint64_t> captureGpuAccumulatedFramesTotal;
extern std::atomic<uint64_t> captureGpuMissedFramesTotal;
extern std::atomic<uint64_t> captureGpuPresentFramesTotal;
extern std::atomic<uint64_t> captureGpuMouseOnlyEventsTotal;
extern std::atomic<uint64_t> captureGpuMetadataOnlyEventsTotal;
extern std::atomic<uint64_t> captureGpuCoalescedEventsTotal;
extern std::atomic<uint64_t> captureCpuFallbackAttemptsTotal;
extern std::atomic<uint64_t> captureCpuFallbackFramesTotal;
#endif

#endif // CAPTURE_H
