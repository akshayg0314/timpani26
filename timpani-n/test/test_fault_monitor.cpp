// SPDX-FileCopyrightText: Copyright 2026 LG Electronics Inc.
// SPDX-License-Identifier: MIT

#include <bpf/libbpf.h>
#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>

#include "fault_monitor.h"

namespace {

struct MockRingBufState {
    std::mutex mutex;
    std::condition_variable cv;

    bool ringbuf_new_returns_null = false;
    int ringbuf_new_calls = 0;
    int ringbuf_poll_calls = 0;
    int ringbuf_free_calls = 0;
    int last_map_fd = -1;

    ring_buffer_sample_fn sample_cb = nullptr;
    void* sample_ctx = nullptr;
    std::deque<std::function<int(ring_buffer_sample_fn, void*)>> poll_actions;
    ring_buffer rb{};

    void Reset()
    {
        std::lock_guard<std::mutex> lock(mutex);
        ringbuf_new_returns_null = false;
        ringbuf_new_calls = 0;
        ringbuf_poll_calls = 0;
        ringbuf_free_calls = 0;
        last_map_fd = -1;
        sample_cb = nullptr;
        sample_ctx = nullptr;
        poll_actions.clear();
    }
};

MockRingBufState g_mock_rb;

}  // namespace

extern "C" {

int bpf_map__fd(const struct bpf_map* /*map*/) { return -1; }

struct ring_buffer* ring_buffer__new(int map_fd,
                                     ring_buffer_sample_fn sample_cb, void* ctx,
                                     const struct ring_buffer_opts* /*opts*/)
{
    std::lock_guard<std::mutex> lock(g_mock_rb.mutex);
    ++g_mock_rb.ringbuf_new_calls;
    g_mock_rb.last_map_fd = map_fd;
    g_mock_rb.sample_cb = sample_cb;
    g_mock_rb.sample_ctx = ctx;
    g_mock_rb.cv.notify_all();
    if (g_mock_rb.ringbuf_new_returns_null) {
        return nullptr;
    }
    return &g_mock_rb.rb;
}

int ring_buffer__poll(struct ring_buffer* /*rb*/, int /*timeout_ms*/)
{
    std::function<int(ring_buffer_sample_fn, void*)> action;
    ring_buffer_sample_fn cb = nullptr;
    void* ctx = nullptr;
    {
        std::lock_guard<std::mutex> lock(g_mock_rb.mutex);
        ++g_mock_rb.ringbuf_poll_calls;
        cb = g_mock_rb.sample_cb;
        ctx = g_mock_rb.sample_ctx;
        if (!g_mock_rb.poll_actions.empty()) {
            action = std::move(g_mock_rb.poll_actions.front());
            g_mock_rb.poll_actions.pop_front();
        }
        g_mock_rb.cv.notify_all();
    }

    if (action) {
        return action(cb, ctx);
    }

    std::this_thread::sleep_for(std::chrono::milliseconds(5));
    return 0;
}

void ring_buffer__free(struct ring_buffer* /*rb*/)
{
    std::lock_guard<std::mutex> lock(g_mock_rb.mutex);
    ++g_mock_rb.ringbuf_free_calls;
    g_mock_rb.cv.notify_all();
}

}  // extern "C"

namespace timpani {
namespace node {
namespace {

FaultEvent MakeFaultEvent(uint64_t workload_hash, uint64_t task_hash,
                          uint8_t fault_type, uint32_t cpu = 1)
{
    FaultEvent ev{};
    ev.workload_id_hash = workload_hash;
    ev.task_id_hash = task_hash;
    ev.cpu = cpu;
    ev.expected_deadline_ns = 1000000;
    ev.actual_completion_ns = 1200000;
    ev.fault_type = fault_type;
    return ev;
}

class FaultMonitorTest : public ::testing::Test
{
  protected:
    void SetUp() override { g_mock_rb.Reset(); }

    void TearDown() override { g_mock_rb.Reset(); }

    bool WaitUntil(
        const std::function<bool()>& pred,
        std::chrono::milliseconds timeout = std::chrono::milliseconds(1000))
    {
        std::unique_lock<std::mutex> lock(g_mock_rb.mutex);
        return g_mock_rb.cv.wait_for(lock, timeout, pred);
    }
};

TEST_F(FaultMonitorTest, StopIsIdempotentWhenNeverStarted)
{
    FaultMonitor monitor;
    monitor.stop();
    monitor.stop();
    EXPECT_EQ(g_mock_rb.ringbuf_new_calls, 0);
}

TEST_F(FaultMonitorTest, NegativeRingbufFdDoesNotCreateRingBuffer)
{
    FaultMonitor monitor;
    monitor.set_ringbuf_fd(-1);
    monitor.start();
    // Give poll_loop a moment to return immediately on ringbuf_fd_ < 0.
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    monitor.stop();

    EXPECT_EQ(g_mock_rb.ringbuf_new_calls, 0);
    EXPECT_EQ(g_mock_rb.ringbuf_poll_calls, 0);
    EXPECT_EQ(g_mock_rb.ringbuf_free_calls, 0);
}

TEST_F(FaultMonitorTest, RingBufferNewFailureExitsPollLoopCleanly)
{
    {
        std::lock_guard<std::mutex> lock(g_mock_rb.mutex);
        g_mock_rb.ringbuf_new_returns_null = true;
    }

    FaultMonitor monitor;
    monitor.set_ringbuf_fd(42);
    monitor.start();

    ASSERT_TRUE(WaitUntil([]() { return g_mock_rb.ringbuf_new_calls == 1; }));
    monitor.stop();

    EXPECT_EQ(g_mock_rb.last_map_fd, 42);
    EXPECT_EQ(g_mock_rb.ringbuf_poll_calls, 0);
    EXPECT_EQ(g_mock_rb.ringbuf_free_calls, 0);
}

TEST_F(FaultMonitorTest, DmissWithinLimitDoesNotInvokeCallback)
{
    std::atomic<int> cb_count{0};
    {
        std::lock_guard<std::mutex> lock(g_mock_rb.mutex);
        g_mock_rb.poll_actions.push_back(
            [](ring_buffer_sample_fn cb, void* ctx) {
                FaultEvent ev1 = MakeFaultEvent(0x100, 0x1, FAULT_DMISS);
                FaultEvent ev2 = MakeFaultEvent(0x100, 0x1, FAULT_DMISS);
                cb(ctx, &ev1, sizeof(ev1));
                cb(ctx, &ev2, sizeof(ev2));
                return 2;
            });
    }

    FaultMonitor monitor;
    monitor.set_ringbuf_fd(7);
    monitor.update_current_limits({{{0x100, 0x1}, 2}});
    monitor.set_callback([&](const FaultEvent&, uint32_t) { ++cb_count; });

    monitor.start();
    ASSERT_TRUE(WaitUntil([]() { return g_mock_rb.ringbuf_poll_calls >= 2; }));
    monitor.stop();

    EXPECT_EQ(cb_count.load(), 0);
    EXPECT_EQ(g_mock_rb.ringbuf_free_calls, 1);
}

TEST_F(FaultMonitorTest, DmissExceedingLimitInvokesCallbackOncePerWorkload)
{
    struct RecordedFault {
        FaultEvent event;
        uint32_t dmiss_count;
    };
    std::mutex cb_mutex;
    std::vector<RecordedFault> recorded;

    {
        std::lock_guard<std::mutex> lock(g_mock_rb.mutex);
        g_mock_rb.poll_actions.push_back(
            [](ring_buffer_sample_fn cb, void* ctx) {
                FaultEvent ev = MakeFaultEvent(0x200, 0x2, FAULT_DMISS, 3);
                // Limit is 2: 1st & 2nd within limit, 3rd triggers callback,
                // 4th deduplicated.
                for (int i = 0; i < 4; ++i) {
                    cb(ctx, &ev, sizeof(ev));
                }
                return 4;
            });
    }

    FaultMonitor monitor;
    monitor.set_ringbuf_fd(8);
    monitor.update_current_limits({{{0x200, 0x2}, 2}});
    monitor.set_callback([&](const FaultEvent& ev, uint32_t dmiss) {
        std::lock_guard<std::mutex> lock(cb_mutex);
        recorded.push_back({ev, dmiss});
    });

    monitor.start();
    ASSERT_TRUE(WaitUntil([]() { return g_mock_rb.ringbuf_poll_calls >= 2; }));
    monitor.stop();

    std::lock_guard<std::mutex> lock(cb_mutex);
    ASSERT_EQ(recorded.size(), 1u);
    EXPECT_EQ(recorded[0].event.workload_id_hash, 0x200u);
    EXPECT_EQ(recorded[0].event.task_id_hash, 0x2u);
    EXPECT_EQ(recorded[0].event.cpu, 3u);
    EXPECT_EQ(recorded[0].dmiss_count, 3u);
}

TEST_F(FaultMonitorTest, SecondTaskInSameWorkloadDoesNotDuplicateReport)
{
    std::atomic<int> cb_count{0};
    {
        std::lock_guard<std::mutex> lock(g_mock_rb.mutex);
        g_mock_rb.poll_actions.push_back(
            [](ring_buffer_sample_fn cb, void* ctx) {
                FaultEvent task_a = MakeFaultEvent(0x300, 0xA, FAULT_DMISS);
                FaultEvent task_b = MakeFaultEvent(0x300, 0xB, FAULT_DMISS);
                // Task A exceeds limit=1 on 2nd dmiss -> reports workload
                // 0x300.
                cb(ctx, &task_a, sizeof(task_a));
                cb(ctx, &task_a, sizeof(task_a));
                // Task B in same workload exceeds limit=1 on 2nd dmiss ->
                // suppressed.
                cb(ctx, &task_b, sizeof(task_b));
                cb(ctx, &task_b, sizeof(task_b));
                return 4;
            });
    }

    FaultMonitor monitor;
    monitor.set_ringbuf_fd(9);
    monitor.update_current_limits({{{0x300, 0xA}, 1}, {{0x300, 0xB}, 1}});
    monitor.set_callback([&](const FaultEvent&, uint32_t) { ++cb_count; });

    monitor.start();
    ASSERT_TRUE(WaitUntil([]() { return g_mock_rb.ringbuf_poll_calls >= 2; }));
    monitor.stop();

    EXPECT_EQ(cb_count.load(), 1);
}

TEST_F(FaultMonitorTest, DmissWithoutConfiguredOrPositiveLimitDoesNotReport)
{
    std::atomic<int> cb_count{0};
    {
        std::lock_guard<std::mutex> lock(g_mock_rb.mutex);
        g_mock_rb.poll_actions.push_back(
            [](ring_buffer_sample_fn cb, void* ctx) {
                FaultEvent no_limit = MakeFaultEvent(0x400, 0x1, FAULT_DMISS);
                FaultEvent zero_limit = MakeFaultEvent(0x401, 0x2, FAULT_DMISS);
                for (int i = 0; i < 3; ++i) {
                    cb(ctx, &no_limit, sizeof(no_limit));
                    cb(ctx, &zero_limit, sizeof(zero_limit));
                }
                return 6;
            });
    }

    FaultMonitor monitor;
    monitor.set_ringbuf_fd(10);
    monitor.update_current_limits({{{0x401, 0x2}, 0}});
    monitor.set_callback([&](const FaultEvent&, uint32_t) { ++cb_count; });

    monitor.start();
    ASSERT_TRUE(WaitUntil([]() { return g_mock_rb.ringbuf_poll_calls >= 2; }));
    monitor.stop();

    EXPECT_EQ(cb_count.load(), 0);
}

TEST_F(FaultMonitorTest, NonDmissFaultAlwaysInvokesCallback)
{
    std::mutex cb_mutex;
    std::vector<uint32_t> dmiss_counts;
    {
        std::lock_guard<std::mutex> lock(g_mock_rb.mutex);
        g_mock_rb.poll_actions.push_back([](ring_buffer_sample_fn cb,
                                            void* ctx) {
            FaultEvent ev = MakeFaultEvent(0x500, 0x5, FAULT_BUDGET_EXCEED, 2);
            cb(ctx, &ev, sizeof(ev));
            cb(ctx, &ev, sizeof(ev));
            return 2;
        });
    }

    FaultMonitor monitor;
    monitor.set_ringbuf_fd(11);
    monitor.set_callback([&](const FaultEvent& ev, uint32_t dmiss) {
        EXPECT_EQ(ev.fault_type, FAULT_BUDGET_EXCEED);
        std::lock_guard<std::mutex> lock(cb_mutex);
        dmiss_counts.push_back(dmiss);
    });

    monitor.start();
    ASSERT_TRUE(WaitUntil([]() { return g_mock_rb.ringbuf_poll_calls >= 2; }));
    monitor.stop();

    std::lock_guard<std::mutex> lock(cb_mutex);
    ASSERT_EQ(dmiss_counts.size(), 2u);
    EXPECT_EQ(dmiss_counts[0], 0u);
    EXPECT_EQ(dmiss_counts[1], 0u);
}

TEST_F(FaultMonitorTest, ClearStateResetsCountersLimitsAndReportedFlag)
{
    std::atomic<int> cb_count{0};
    {
        std::lock_guard<std::mutex> lock(g_mock_rb.mutex);
        g_mock_rb.poll_actions.push_back(
            [](ring_buffer_sample_fn cb, void* ctx) {
                FaultEvent ev = MakeFaultEvent(0x600, 0x6, FAULT_DMISS);
                cb(ctx, &ev, sizeof(ev));
                cb(ctx, &ev, sizeof(ev));
                return 2;
            });
    }

    FaultMonitor monitor;
    monitor.set_ringbuf_fd(12);
    monitor.update_current_limits({{{0x600, 0x6}, 1}});
    monitor.set_callback([&](const FaultEvent&, uint32_t) { ++cb_count; });

    monitor.start();
    ASSERT_TRUE(WaitUntil([]() { return g_mock_rb.ringbuf_poll_calls >= 2; }));
    monitor.stop();
    EXPECT_EQ(cb_count.load(), 1);

    // Clear state, reconfigure limit, and verify the workload can report again.
    monitor.clear_state();
    monitor.update_current_limits({{{0x600, 0x6}, 1}});
    {
        std::lock_guard<std::mutex> lock(g_mock_rb.mutex);
        g_mock_rb.ringbuf_poll_calls = 0;
        g_mock_rb.poll_actions.push_back(
            [](ring_buffer_sample_fn cb, void* ctx) {
                FaultEvent ev = MakeFaultEvent(0x600, 0x6, FAULT_DMISS);
                cb(ctx, &ev, sizeof(ev));
                cb(ctx, &ev, sizeof(ev));
                return 2;
            });
    }

    monitor.start();
    ASSERT_TRUE(WaitUntil([]() { return g_mock_rb.ringbuf_poll_calls >= 2; }));
    monitor.stop();
    EXPECT_EQ(cb_count.load(), 2);
}

}  // namespace
}  // namespace node
}  // namespace timpani
