// Latest-only frame ring regressions (2026-12-14 campaign).
// The ring must publish shallow headers (no pixel copy), never expose a torn
// header, never grow beyond one frame, and stay correct under a real producer
// and consumer thread.
#include "capture/capture.h"

#include <atomic>
#include <chrono>
#include <iostream>
#include <stdexcept>
#include <thread>
#include <vector>

namespace
{
void require(bool condition, const char* message)
{
    if (!condition) throw std::runtime_error(message);
}

cv::Mat makeFrame(int value, int side = 64)
{
    // 3-channel 8-bit frame filled with a single value: cheap to build and the
    // value identifies which publish a reader got.
    cv::Mat frame(side, side, CV_8UC3, cv::Scalar(value, value, value));
    return frame;
}

void emptyRingReturnsNothing()
{
    LatestFrameRing ring;
    cv::Mat out;
    require(ring.latest(out) == false, "empty ring returned a frame");
    require(ring.empty(), "empty ring is not reported empty");
    require(ring.depth() == 0, "empty ring depth is not zero");
}

void latestReturnsNewestWithoutCopying()
{
    LatestFrameRing ring;
    cv::Mat first = makeFrame(10);
    ring.publish(first);

    cv::Mat out;
    require(ring.latest(out), "ring did not return the published frame");
    require(out.size() == first.size(), "ring returned a differently sized frame");
    require(out.data == first.data, "ring copied the pixels instead of sharing the header");
    require(ring.depth() <= 1, "latest-only ring reported a depth above one");

    cv::Mat newest = makeFrame(20);
    ring.publish(newest);
    require(ring.latest(out), "ring did not return the newest frame");
    require(out.data == newest.data, "ring did not overwrite with the newest header");
    require(out.at<cv::Vec3b>(0, 0)[0] == 20, "ring returned stale pixels");
}

void unreadFramesAreDroppedByDesign()
{
    LatestFrameRing ring;
    cv::Mat out;
    ring.publish(makeFrame(1));
    ring.publish(makeFrame(2));
    ring.publish(makeFrame(3));
    require(ring.published() == 3, "publish counter does not match");
    require(ring.dropped() == 2, "unread publishes were not counted as dropped");
    require(ring.latest(out), "ring lost the last frame");
    require(out.at<cv::Vec3b>(0, 0)[0] == 3, "ring did not keep the newest frame");
    require(ring.depth() == 1, "ring depth after publish is not one");
}

void headerSnapshotsStayAlive()
{
    // A reader keeps a shallow header; later publishes must not invalidate the
    // pixels it still holds.
    LatestFrameRing ring;
    cv::Mat kept;
    ring.publish(makeFrame(7));
    require(ring.latest(kept), "initial publish was not readable");
    for (int i = 0; i < 10; ++i)
        ring.publish(makeFrame(40 + i));
    require(kept.at<cv::Vec3b>(0, 0)[0] == 7, "a kept header was invalidated by newer publishes");
}

void concurrentProducerAndConsumer()
{
    LatestFrameRing ring;
    std::atomic<bool> stop{ false };
    std::atomic<uint64_t> produced{ 0 };
    std::atomic<uint64_t> read{ 0 };
    std::atomic<bool> badFrame{ false };

    std::thread producer([&]() {
        int value = 1;
        while (!stop.load(std::memory_order_relaxed))
        {
            ring.publish(makeFrame(value));
            ++value;
            if (value > 250) value = 1;
            produced.fetch_add(1, std::memory_order_relaxed);
        }
    });

    std::thread consumer([&]() {
        while (!stop.load(std::memory_order_relaxed))
        {
            cv::Mat out;
            if (!ring.latest(out))
                continue;
            if (out.empty() || out.type() != CV_8UC3 || out.cols != 64 || out.rows != 64)
            {
                badFrame.store(true, std::memory_order_relaxed);
                break;
            }
            read.fetch_add(1, std::memory_order_relaxed);
            if (ring.depth() > 1)
            {
                badFrame.store(true, std::memory_order_relaxed);
                break;
            }
        }
    });

    std::this_thread::sleep_for(std::chrono::milliseconds(600));
    stop.store(true, std::memory_order_relaxed);
    producer.join();
    consumer.join();

    require(!badFrame.load(), "concurrent consumer saw a torn or empty frame");
    require(produced.load() > 1000, "producer made too little progress");
    require(read.load() > 0, "consumer never read a frame");
    require(ring.depth() <= 1, "ring grew beyond one frame");
}

void clearResetsState()
{
    LatestFrameRing ring;
    ring.publish(makeFrame(5));
    ring.clear();
    cv::Mat out;
    require(ring.latest(out) == false, "cleared ring returned a frame");
    require(ring.empty(), "cleared ring is not empty");
}
} // namespace

int main()
{
    try
    {
        emptyRingReturnsNothing();
        latestReturnsNewestWithoutCopying();
        unreadFramesAreDroppedByDesign();
        headerSnapshotsStayAlive();
        clearResetsState();
        concurrentProducerAndConsumer();
    }
    catch (const std::exception& error)
    {
        std::cerr << "frame_ring_regressions failed: " << error.what() << std::endl;
        return 1;
    }
    std::cout << "frame_ring_regressions passed" << std::endl;
    return 0;
}
