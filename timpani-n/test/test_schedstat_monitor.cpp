// SPDX-FileCopyrightText: Copyright 2026 LG Electronics Inc.
// SPDX-License-Identifier: MIT

#include <gtest/gtest.h>

#include <atomic>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>

#include <bpf/bpf.h>
#include <bpf/libbpf.h>
#include "schedstat.skel.h"
#include "schedstat_monitor.h"

namespace {

struct MockBpfState {
    std::mutex mutex;
    std::condition_variable cv;

    bool open_returns_null = false;
    int load_result = 0;
    int attach_result = 0;
    bool ringbuf_new_returns_null = false;
    int pid_filter_fd = 10;

    int open_calls = 0;
    int load_calls = 0;
    int attach_calls = 0;
    int destroy_calls = 0;
    int ringbuf_new_calls = 0;
    int ringbuf_free_calls = 0;

    int update_elem_result = 0;
    int update_elem_calls = 0;
    int last_update_fd = -1;
    pid_t last_update_pid = -1;
    uint8_t last_update_val = 0;
    uint64_t last_update_flags = 0;

    int delete_elem_result = 0;
    int delete_elem_errno = 0;
    int delete_elem_calls = 0;
    int last_delete_fd = -1;
    pid_t last_delete_pid = -1;

    ring_buffer_sample_fn sample_cb = nullptr;
    void* sample_ctx = nullptr;

    std::deque<std::function<int(ring_buffer_sample_fn, void*)>> poll_actions;

    bpf_map buffer_map{};
    bpf_map pid_filter_map{};
    schedstat_bpf skel{};
    ring_buffer rb{};

    void Reset() {
        std::lock_guard<std::mutex> lock(mutex);
        open_returns_null = false;
        load_result = 0;
        attach_result = 0;
        ringbuf_new_returns_null = false;
        pid_filter_fd = 10;

        open_calls = 0;
        load_calls = 0;
        attach_calls = 0;
        destroy_calls = 0;
        ringbuf_new_calls = 0;
        ringbuf_free_calls = 0;

        update_elem_result = 0;
        update_elem_calls = 0;
        last_update_fd = -1;
        last_update_pid = -1;
        last_update_val = 0;
        last_update_flags = 0;

        delete_elem_result = 0;
        delete_elem_errno = 0;
        delete_elem_calls = 0;
        last_delete_fd = -1;
        last_delete_pid = -1;

        sample_cb = nullptr;
        sample_ctx = nullptr;
        poll_actions.clear();

        skel.maps.buffer = &buffer_map;
        skel.maps.pid_filter_map = &pid_filter_map;
    }
};

MockBpfState& State() {
    static MockBpfState state;
    return state;
}

}  // namespace

extern "C" {

struct schedstat_bpf* schedstat_bpf__open(void) {
    auto& s = State();
    std::lock_guard<std::mutex> lock(s.mutex);
    ++s.open_calls;
    return s.open_returns_null ? nullptr : &s.skel;
}

int schedstat_bpf__load(struct schedstat_bpf* obj) {
    auto& s = State();
    std::lock_guard<std::mutex> lock(s.mutex);
    ++s.load_calls;
    (void)obj;
    return s.load_result;
}

int schedstat_bpf__attach(struct schedstat_bpf* obj) {
    auto& s = State();
    std::lock_guard<std::mutex> lock(s.mutex);
    ++s.attach_calls;
    (void)obj;
    return s.attach_result;
}

void schedstat_bpf__destroy(struct schedstat_bpf* obj) {
    auto& s = State();
    std::lock_guard<std::mutex> lock(s.mutex);
    ++s.destroy_calls;
    (void)obj;
}

int bpf_map__fd(const struct bpf_map* map) {
    auto& s = State();
    std::lock_guard<std::mutex> lock(s.mutex);
    if (map == &s.buffer_map) {
        return 9;
    }
    if (map == &s.pid_filter_map) {
        return s.pid_filter_fd;
    }
    return -1;
}

struct ring_buffer* ring_buffer__new(int map_fd,
                                     ring_buffer_sample_fn sample_cb,
                                     void* ctx,
                                     const struct ring_buffer_opts* opts) {
    auto& s = State();
    std::lock_guard<std::mutex> lock(s.mutex);
    ++s.ringbuf_new_calls;
    (void)map_fd;
    (void)opts;
    if (s.ringbuf_new_returns_null) {
        return nullptr;
    }
    s.sample_cb = sample_cb;
    s.sample_ctx = ctx;
    return &s.rb;
}

int ring_buffer__poll(struct ring_buffer* rb, int timeout_ms) {
    (void)rb;
    (void)timeout_ms;
    auto& s = State();

    std::function<int(ring_buffer_sample_fn, void*)> action;
    ring_buffer_sample_fn cb = nullptr;
    void* ctx = nullptr;
    {
        std::unique_lock<std::mutex> lock(s.mutex);
        if (!s.poll_actions.empty()) {
            action = std::move(s.poll_actions.front());
            s.poll_actions.pop_front();
            cb = s.sample_cb;
            ctx = s.sample_ctx;
        }
    }

    if (action) {
        return action(cb, ctx);
    }

    std::this_thread::sleep_for(std::chrono::milliseconds(5));
    return 0;
}

void ring_buffer__free(struct ring_buffer* rb) {
    auto& s = State();
    std::lock_guard<std::mutex> lock(s.mutex);
    ++s.ringbuf_free_calls;
    (void)rb;
}

int bpf_map_update_elem(int fd, const void* key, const void* value, __u64 flags) {
    auto& s = State();
    std::lock_guard<std::mutex> lock(s.mutex);
    ++s.update_elem_calls;
    s.last_update_fd = fd;
    s.last_update_pid = *static_cast<const pid_t*>(key);
    s.last_update_val = *static_cast<const uint8_t*>(value);
    s.last_update_flags = flags;
    return s.update_elem_result;
}

int bpf_map_delete_elem(int fd, const void* key) {
    auto& s = State();
    std::lock_guard<std::mutex> lock(s.mutex);
    ++s.delete_elem_calls;
    s.last_delete_fd = fd;
    s.last_delete_pid = *static_cast<const pid_t*>(key);
    if (s.delete_elem_result != 0) {
        errno = s.delete_elem_errno;
    }
    return s.delete_elem_result;
}

}  // extern "C"

namespace timpani {
namespace node {
namespace {

class SchedstatMonitorTest : public ::testing::Test {
protected:
    void SetUp() override {
        State().Reset();
    }
};

#ifndef CONFIG_TRACE_BPF_EVENT

TEST_F(SchedstatMonitorTest, InitialStateIsInactiveWhenDisabled) {
    SchedstatMonitor monitor;
    EXPECT_FALSE(monitor.is_active());
}

TEST_F(SchedstatMonitorTest, StartReturnsFalseWhenTracingDisabled) {
    SchedstatMonitor monitor;
    bool called = false;
    EXPECT_FALSE(monitor.start([&called](const schedstat_event&) { called = true; }));
    EXPECT_FALSE(monitor.is_active());
    EXPECT_FALSE(called);
}

TEST_F(SchedstatMonitorTest, AddAndRemovePidReturnFalseWhenTracingDisabled) {
    SchedstatMonitor monitor;
    EXPECT_FALSE(monitor.add_pid(1234));
    EXPECT_FALSE(monitor.add_pid(0));
    EXPECT_FALSE(monitor.add_pid(-1));
    EXPECT_FALSE(monitor.remove_pid(1234));
    EXPECT_FALSE(monitor.remove_pid(0));
    EXPECT_FALSE(monitor.remove_pid(-1));
}

TEST_F(SchedstatMonitorTest, StopIsIdempotentWhenNeverStarted) {
    SchedstatMonitor monitor;
    EXPECT_NO_THROW(monitor.stop());
    EXPECT_NO_THROW(monitor.stop());
    EXPECT_FALSE(monitor.is_active());
}

#else  // CONFIG_TRACE_BPF_EVENT

TEST_F(SchedstatMonitorTest, StartWithNullCallbackReturnsFalse) {
    SchedstatMonitor monitor;
    EXPECT_FALSE(monitor.start(nullptr));
    EXPECT_FALSE(monitor.is_active());
    EXPECT_EQ(State().open_calls, 0);
}

TEST_F(SchedstatMonitorTest, StartFailsWhenOpenReturnsNull) {
    State().open_returns_null = true;
    SchedstatMonitor monitor;

    EXPECT_FALSE(monitor.start([](const schedstat_event&) {}));
    EXPECT_FALSE(monitor.is_active());
    EXPECT_EQ(State().open_calls, 1);
    EXPECT_EQ(State().destroy_calls, 0);
}

TEST_F(SchedstatMonitorTest, StartFailsWhenLoadFailsAndDestroysSkeleton) {
    State().load_result = -1;
    SchedstatMonitor monitor;

    EXPECT_FALSE(monitor.start([](const schedstat_event&) {}));
    EXPECT_FALSE(monitor.is_active());
    EXPECT_EQ(State().load_calls, 1);
    EXPECT_EQ(State().destroy_calls, 1);
    EXPECT_EQ(State().ringbuf_free_calls, 0);
}

TEST_F(SchedstatMonitorTest, StartFailsWhenRingBufferNewFailsAndDestroysSkeleton) {
    State().ringbuf_new_returns_null = true;
    SchedstatMonitor monitor;

    EXPECT_FALSE(monitor.start([](const schedstat_event&) {}));
    EXPECT_FALSE(monitor.is_active());
    EXPECT_EQ(State().ringbuf_new_calls, 1);
    EXPECT_EQ(State().destroy_calls, 1);
    EXPECT_EQ(State().ringbuf_free_calls, 0);
}

TEST_F(SchedstatMonitorTest, StartFailsWhenAttachFailsAndCleansUp) {
    State().attach_result = -1;
    SchedstatMonitor monitor;

    EXPECT_FALSE(monitor.start([](const schedstat_event&) {}));
    EXPECT_FALSE(monitor.is_active());
    EXPECT_EQ(State().attach_calls, 1);
    EXPECT_EQ(State().ringbuf_free_calls, 1);
    EXPECT_EQ(State().destroy_calls, 1);
}

TEST_F(SchedstatMonitorTest, StartFailsWhenPidFilterMapFdInvalidAndCleansUp) {
    State().pid_filter_fd = -1;
    SchedstatMonitor monitor;

    EXPECT_FALSE(monitor.start([](const schedstat_event&) {}));
    EXPECT_FALSE(monitor.is_active());
    EXPECT_EQ(State().ringbuf_free_calls, 1);
    EXPECT_EQ(State().destroy_calls, 1);
}

TEST_F(SchedstatMonitorTest, StartSucceedsIsIdempotentAndStopCleansUp) {
    SchedstatMonitor monitor;
    EXPECT_FALSE(monitor.is_active());

    ASSERT_TRUE(monitor.start([](const schedstat_event&) {}));
    EXPECT_TRUE(monitor.is_active());

    // Calling start again while active must be a no-op returning true
    EXPECT_TRUE(monitor.start([](const schedstat_event&) {}));
    EXPECT_EQ(State().open_calls, 1);

    monitor.stop();
    EXPECT_FALSE(monitor.is_active());
    EXPECT_EQ(State().ringbuf_free_calls, 1);
    EXPECT_EQ(State().destroy_calls, 1);

    // Calling stop again is safe and does not double-free
    monitor.stop();
    EXPECT_EQ(State().ringbuf_free_calls, 1);
    EXPECT_EQ(State().destroy_calls, 1);
}

TEST_F(SchedstatMonitorTest, AddPidValidatesInputAndUpdatesBpfMap) {
    SchedstatMonitor monitor;
    // Inactive monitor rejects add_pid
    EXPECT_FALSE(monitor.add_pid(100));

    ASSERT_TRUE(monitor.start([](const schedstat_event&) {}));

    EXPECT_FALSE(monitor.add_pid(0));
    EXPECT_FALSE(monitor.add_pid(-42));
    EXPECT_EQ(State().update_elem_calls, 0);

    EXPECT_TRUE(monitor.add_pid(1234));
    EXPECT_EQ(State().update_elem_calls, 1);
    EXPECT_EQ(State().last_update_fd, 10);
    EXPECT_EQ(State().last_update_pid, 1234);
    EXPECT_EQ(State().last_update_val, 1u);
    EXPECT_EQ(State().last_update_flags, static_cast<uint64_t>(BPF_ANY));

    State().update_elem_result = -1;
    EXPECT_FALSE(monitor.add_pid(5678));

    monitor.stop();
    EXPECT_FALSE(monitor.add_pid(1234));
}

TEST_F(SchedstatMonitorTest, RemovePidValidatesInputAndHandlesEnoent) {
    SchedstatMonitor monitor;
    // Invalid fd (-1) before start
    EXPECT_FALSE(monitor.remove_pid(100));

    ASSERT_TRUE(monitor.start([](const schedstat_event&) {}));

    EXPECT_FALSE(monitor.remove_pid(0));
    EXPECT_FALSE(monitor.remove_pid(-7));
    EXPECT_EQ(State().delete_elem_calls, 0);

    // Normal deletion succeeds
    State().delete_elem_result = 0;
    EXPECT_TRUE(monitor.remove_pid(1234));
    EXPECT_EQ(State().last_delete_fd, 10);
    EXPECT_EQ(State().last_delete_pid, 1234);

    // Missing entry (ENOENT) is treated as success
    State().delete_elem_result = -1;
    State().delete_elem_errno = ENOENT;
    EXPECT_TRUE(monitor.remove_pid(1234));

    // Other errors fail
    State().delete_elem_result = -1;
    State().delete_elem_errno = EPERM;
    EXPECT_FALSE(monitor.remove_pid(1234));

    monitor.stop();
    EXPECT_FALSE(monitor.remove_pid(1234));
}

TEST_F(SchedstatMonitorTest, PollLoopDeliversValidEventsAndIgnoresMalformedSamples) {
    std::mutex ev_mutex;
    std::condition_variable ev_cv;
    std::vector<schedstat_event> received;

    {
        std::lock_guard<std::mutex> lock(State().mutex);
        State().poll_actions.push_back([](ring_buffer_sample_fn cb, void* ctx) -> int {
            // Null data and truncated sample must be ignored
            cb(ctx, nullptr, sizeof(schedstat_event));
            char small_buf[4] = {};
            cb(ctx, small_buf, sizeof(small_buf));
            return 0;
        });
        State().poll_actions.push_back([](ring_buffer_sample_fn cb, void* ctx) -> int {
            schedstat_event ev = {777, 3, 1000ULL, 2000ULL, 5000ULL};
            cb(ctx, &ev, sizeof(ev));
            return 1;
        });
    }

    SchedstatMonitor monitor;
    ASSERT_TRUE(monitor.start([&](const schedstat_event& ev) {
        std::lock_guard<std::mutex> lock(ev_mutex);
        received.push_back(ev);
        ev_cv.notify_all();
    }));

    {
        std::unique_lock<std::mutex> lock(ev_mutex);
        ASSERT_TRUE(ev_cv.wait_for(lock, std::chrono::seconds(2), [&]() {
            return received.size() >= 1;
        }));
    }

    monitor.stop();

    ASSERT_EQ(received.size(), 1u);
    EXPECT_EQ(received[0].pid, 777);
    EXPECT_EQ(received[0].cpu, 3);
    EXPECT_EQ(received[0].ts_wakeup, 1000ULL);
    EXPECT_EQ(received[0].ts_start, 2000ULL);
    EXPECT_EQ(received[0].ts_stop, 5000ULL);
}

TEST_F(SchedstatMonitorTest, PollLoopContinuesOnEintrAndExitsOnFatalError) {
    std::mutex ev_mutex;
    std::condition_variable ev_cv;
    int received_count = 0;
    bool fatal_hit = false;

    {
        std::lock_guard<std::mutex> lock(State().mutex);
        // 1. -EINTR must NOT terminate the loop
        State().poll_actions.push_back([](ring_buffer_sample_fn, void*) -> int {
            return -EINTR;
        });
        // 2. Subsequent event must still be delivered
        State().poll_actions.push_back([](ring_buffer_sample_fn cb, void* ctx) -> int {
            schedstat_event ev = {888, 1, 10ULL, 20ULL, 30ULL};
            cb(ctx, &ev, sizeof(ev));
            return 1;
        });
        // 3. Fatal error (< 0 and != -EINTR) breaks out of poll_loop
        State().poll_actions.push_back([&](ring_buffer_sample_fn, void*) -> int {
            {
                std::lock_guard<std::mutex> lock(ev_mutex);
                fatal_hit = true;
            }
            ev_cv.notify_all();
            return -EINVAL;
        });
    }

    SchedstatMonitor monitor;
    ASSERT_TRUE(monitor.start([&](const schedstat_event&) {
        {
            std::lock_guard<std::mutex> lock(ev_mutex);
            ++received_count;
        }
        ev_cv.notify_all();
    }));

    {
        std::unique_lock<std::mutex> lock(ev_mutex);
        ASSERT_TRUE(ev_cv.wait_for(lock, std::chrono::seconds(2), [&]() {
            return received_count == 1 && fatal_hit;
        }));
    }

    monitor.stop();
    EXPECT_EQ(received_count, 1);
    EXPECT_TRUE(fatal_hit);
}

#endif  // CONFIG_TRACE_BPF_EVENT

}  // namespace
}  // namespace node
}  // namespace timpani
