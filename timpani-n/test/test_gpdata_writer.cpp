// SPDX-FileCopyrightText: Copyright 2026 LG Electronics Inc.
// SPDX-License-Identifier: MIT

#include <gtest/gtest.h>

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <thread>
#include <unistd.h>
#include <vector>

#include "gpdata_writer.h"

namespace fs = std::filesystem;

namespace timpani {
namespace node {
namespace {

struct ParsedGpdataLine {
    std::string task_name;
    int col2;
    int col3;
    std::string cpu_label;
    int col5;
    uint64_t ts_wakeup_us;
    uint64_t ts_start_us;
    uint64_t ts_stop_us;
    int col9;
};

bool ParseLine(const std::string& line, ParsedGpdataLine& out) {
    std::istringstream iss(line);
    return static_cast<bool>(
        iss >> out.task_name >> out.col2 >> out.col3 >> out.cpu_label >>
        out.col5 >> out.ts_wakeup_us >> out.ts_start_us >> out.ts_stop_us >>
        out.col9);
}

std::vector<std::string> ReadLines(const fs::path& file_path) {
    std::vector<std::string> lines;
    std::ifstream ifs(file_path);
    std::string line;
    while (std::getline(ifs, line)) {
        if (!line.empty()) {
            lines.push_back(line);
        }
    }
    return lines;
}

class GpdataWriterTest : public ::testing::Test {
protected:
    void SetUp() override {
        orig_cwd_ = fs::current_path();
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        work_dir_ = fs::temp_directory_path() /
                    ("timpani_gpdata_writer_test_" + std::to_string(stamp));
        fs::create_directories(work_dir_);
        ASSERT_EQ(chdir(work_dir_.c_str()), 0);
    }

    void TearDown() override {
        std::error_code ec;
        if (!orig_cwd_.empty()) {
            (void)chdir(orig_cwd_.c_str());
        }
        fs::remove_all(work_dir_, ec);
    }

    fs::path orig_cwd_;
    fs::path work_dir_;
};

TEST_F(GpdataWriterTest, WriteEventBeforeStartIsIgnored) {
    GpdataWriter writer("nodeA");
    schedstat_event ev = {100, 2, 1000ULL, 2000ULL, 3000ULL};

    writer.write_event(ev, "brake_ctrl");

    EXPECT_FALSE(fs::exists(work_dir_ / "nodeA.gpdata"));
}

TEST_F(GpdataWriterTest, EmptyNodeIdDefaultsToNode) {
    GpdataWriter writer("");
    ASSERT_TRUE(writer.start());

    schedstat_event ev = {101, 3, 10000ULL, 20000ULL, 30000ULL};
    writer.write_event(ev, "steer");
    writer.stop();

    const fs::path expected_file = work_dir_ / "node.gpdata";
    ASSERT_TRUE(fs::exists(expected_file));

    auto lines = ReadLines(expected_file);
    ASSERT_EQ(lines.size(), 1u);

    ParsedGpdataLine parsed = {};
    ASSERT_TRUE(ParseLine(lines[0], parsed));
    EXPECT_EQ(parsed.task_name, "steer");
    EXPECT_EQ(parsed.cpu_label, "node-C3");
}

TEST_F(GpdataWriterTest, StartIsIdempotentAndStopRestartWorks) {
    GpdataWriter writer("node1");
    writer.stop();  // Safe before start

    ASSERT_TRUE(writer.start());
    ASSERT_TRUE(writer.start());  // Idempotent

    schedstat_event ev1 = {10, 1, 100000ULL, 101000ULL, 105000ULL};
    writer.write_event(ev1, "task_1");
    writer.stop();
    writer.stop();  // Idempotent

    // Ignored while stopped
    schedstat_event ev_ignored = {10, 1, 200000ULL, 201000ULL, 205000ULL};
    writer.write_event(ev_ignored, "ignored_task");

    // Note: restarting opens "<node_id>.gpdata" with "w+" (truncating old file)
    ASSERT_TRUE(writer.start());
    schedstat_event ev2 = {10, 2, 300000ULL, 302000ULL, 308000ULL};
    writer.write_event(ev2, "task_2");
    writer.stop();

    auto lines = ReadLines(work_dir_ / "node1.gpdata");
    ASSERT_EQ(lines.size(), 1u);

    ParsedGpdataLine parsed = {};
    ASSERT_TRUE(ParseLine(lines[0], parsed));
    EXPECT_EQ(parsed.task_name, "task_2");
    EXPECT_EQ(parsed.cpu_label, "node1-C2");
}

TEST_F(GpdataWriterTest, WriteEventFormatsColumnsAndMicrosecondDeltas) {
    GpdataWriter writer("ecu_front");
    ASSERT_TRUE(writer.start());

    const uint64_t base_ns = 1000000000ULL;
    schedstat_event ev1 = {
        42,
        2,
        base_ns,
        base_ns + 5000ULL,   // +5 us
        base_ns + 25000ULL,  // +25 us
    };
    schedstat_event ev2 = {
        42,
        2,
        base_ns + 100000ULL,  // +100 us from ev1.ts_wakeup
        base_ns + 105000ULL,
        base_ns + 125000ULL,
    };

    writer.write_event(ev1, "fcw_task");
    writer.write_event(ev2, "fcw_task");
    writer.stop();

    auto lines = ReadLines(work_dir_ / "ecu_front.gpdata");
    ASSERT_EQ(lines.size(), 2u);

    // Verify left-aligned 16-char task name formatting
    EXPECT_EQ(lines[0].substr(0, 16), "fcw_task        ");

    ParsedGpdataLine p1 = {};
    ParsedGpdataLine p2 = {};
    ASSERT_TRUE(ParseLine(lines[0], p1));
    ASSERT_TRUE(ParseLine(lines[1], p2));

    EXPECT_EQ(p1.task_name, "fcw_task");
    EXPECT_EQ(p1.col2, 0);
    EXPECT_EQ(p1.col3, 0);
    EXPECT_EQ(p1.cpu_label, "ecu_front-C2");
    EXPECT_EQ(p1.col5, 0);
    EXPECT_EQ(p1.col9, 0);

    EXPECT_EQ(p1.ts_start_us - p1.ts_wakeup_us, 5u);
    EXPECT_EQ(p1.ts_stop_us - p1.ts_start_us, 20u);
    EXPECT_EQ(p2.ts_wakeup_us - p1.ts_wakeup_us, 100u);
    EXPECT_EQ(p2.ts_start_us - p2.ts_wakeup_us, 5u);
    EXPECT_EQ(p2.ts_stop_us - p2.ts_start_us, 20u);
}

TEST_F(GpdataWriterTest, RoundsSubMicrosecondDeltasUpConsistentWithCeiling) {
    GpdataWriter writer("round_node");
    ASSERT_TRUE(writer.start());

    const uint64_t base_ns = 500000000ULL;
    // Across a +1000 ns step, ns_to_us_round_up increases by exactly 1 us.
    // Across a +1001 ns step, the delta is either 1 us or 2 us depending on offset alignment.
    schedstat_event ev1 = {1, 0, base_ns, base_ns + 1000ULL, base_ns + 2001ULL};
    schedstat_event ev2 = {1, 0, base_ns + 1000ULL, base_ns + 2000ULL, base_ns + 3001ULL};

    writer.write_event(ev1, "t");
    writer.write_event(ev2, "t");
    writer.stop();

    auto lines = ReadLines(work_dir_ / "round_node.gpdata");
    ASSERT_EQ(lines.size(), 2u);

    ParsedGpdataLine p1 = {};
    ParsedGpdataLine p2 = {};
    ASSERT_TRUE(ParseLine(lines[0], p1));
    ASSERT_TRUE(ParseLine(lines[1], p2));

    EXPECT_EQ(p2.ts_wakeup_us - p1.ts_wakeup_us, 1u);
    EXPECT_GE(p1.ts_stop_us - p1.ts_start_us, 1u);
    EXPECT_LE(p1.ts_stop_us - p1.ts_start_us, 2u);
}

TEST_F(GpdataWriterTest, UnwritablePathStopsWriterGracefully) {
    GpdataWriter writer("/nonexistent_timpani_dir_999/bad_node");
    ASSERT_TRUE(writer.start());

    schedstat_event ev = {1, 0, 1000ULL, 2000ULL, 3000ULL};
    EXPECT_NO_THROW(writer.write_event(ev, "task_fail"));
    // Subsequent call after writer transitioned to stopped must also be safe
    EXPECT_NO_THROW(writer.write_event(ev, "task_fail"));
}

TEST_F(GpdataWriterTest, ConcurrentWriteEventsAreThreadSafe) {
    GpdataWriter writer("mt_node");
    ASSERT_TRUE(writer.start());

    constexpr int kThreads = 4;
    constexpr int kEventsPerThread = 50;
    std::vector<std::thread> threads;
    threads.reserve(kThreads);

    for (int t = 0; t < kThreads; ++t) {
        threads.emplace_back([&writer, t]() {
            for (int i = 0; i < kEventsPerThread; ++i) {
                const uint64_t ts = 1000000ULL + static_cast<uint64_t>(i) * 10000ULL;
                schedstat_event ev = {100 + t, t, ts, ts + 1000ULL, ts + 4000ULL};
                writer.write_event(ev, "worker_" + std::to_string(t));
            }
        });
    }

    for (auto& th : threads) {
        th.join();
    }
    writer.stop();

    auto lines = ReadLines(work_dir_ / "mt_node.gpdata");
    ASSERT_EQ(lines.size(), static_cast<size_t>(kThreads * kEventsPerThread));

    for (const auto& line : lines) {
        ParsedGpdataLine parsed = {};
        ASSERT_TRUE(ParseLine(line, parsed)) << "Corrupted line: " << line;
        EXPECT_EQ(parsed.ts_start_us - parsed.ts_wakeup_us, 1u);
        EXPECT_EQ(parsed.ts_stop_us - parsed.ts_start_us, 3u);
    }
}

}  // namespace
}  // namespace node
}  // namespace timpani
