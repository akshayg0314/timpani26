// SPDX-FileCopyrightText: Copyright 2026 LG Electronics Inc.
// SPDX-License-Identifier: MIT

#include <gtest/gtest.h>

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include <sys/stat.h>
#include <vector>

#include "task_registry.h"

namespace fs = std::filesystem;

namespace {

struct RecordedMetaCall {
    uint32_t tid;
    TaskMeta meta;
};

std::vector<RecordedMetaCall>& RecordedCalls() {
    static std::vector<RecordedMetaCall> calls;
    return calls;
}

}  // namespace

namespace timpani {
namespace node {

BpfLoader::BpfLoader() : active_map_idx_(0), skel_(nullptr) {}
BpfLoader::~BpfLoader() = default;

bool BpfLoader::update_task_meta(uint32_t pid, const TaskMeta& meta) {
    RecordedCalls().push_back({pid, meta});
    return true;
}

class TaskRegistryTest : public ::testing::Test {
protected:
    void SetUp() override {
        RecordedCalls().clear();
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        root_dir_ = fs::temp_directory_path() /
                    ("timpani_task_registry_test_" + std::to_string(stamp));
        cgroup_dir_ = root_dir_ / "cgroup";
        proc_dir_ = root_dir_ / "proc";
        fs::create_directories(cgroup_dir_);
        fs::create_directories(proc_dir_);
    }

    void TearDown() override {
        std::error_code ec;
        fs::remove_all(root_dir_, ec);
    }

    void ConfigureRegistryPaths(TaskRegistry& registry,
                                const fs::path& cgroup_override = fs::path()) {
        registry.cgroup_base_dir_ =
            (cgroup_override.empty() ? cgroup_dir_ : cgroup_override).string() + "/";
        registry.proc_base_dir_ = proc_dir_.string() + "/";
    }

    uint64_t CreateCgroup(const std::string& name, const std::vector<int>& pids) {
        fs::path cg_path = cgroup_dir_ / name;
        fs::create_directories(cg_path);
        std::ofstream ofs(cg_path / "cgroup.procs");
        for (int pid : pids) {
            ofs << pid << "\n";
        }
        ofs.close();

        struct stat st = {};
        EXPECT_EQ(stat(cg_path.c_str(), &st), 0);
        return static_cast<uint64_t>(st.st_ino);
    }

    void CreateProcThread(int pid, uint32_t tid, const std::string& comm) {
        fs::path tid_dir = proc_dir_ / std::to_string(pid) / "task" / std::to_string(tid);
        fs::create_directories(tid_dir);
        std::ofstream ofs(tid_dir / "comm");
        ofs << comm << "\n";
    }

    BpfLoader bpf_loader_;
    fs::path root_dir_;
    fs::path cgroup_dir_;
    fs::path proc_dir_;
};

TEST_F(TaskRegistryTest, MissingCgroupBaseDirDoesNothing) {
    TaskRegistry registry(bpf_loader_);
    registry.register_task("brake_ctrl", 0x1234UL);
    ConfigureRegistryPaths(registry, root_dir_ / "does_not_exist");

    EXPECT_NO_THROW(registry.scan_cgroups());
    EXPECT_TRUE(RecordedCalls().empty());
}

TEST_F(TaskRegistryTest, EmptyCgroupDirAndRegularFilesAreIgnored) {
    {
        std::ofstream regular_file(cgroup_dir_ / "cgroup.controllers");
        regular_file << "cpu memory\n";
    }

    TaskRegistry registry(bpf_loader_);
    ConfigureRegistryPaths(registry);
    registry.register_task("brake_ctrl", 0x1234UL);

    registry.scan_cgroups();
    EXPECT_TRUE(RecordedCalls().empty());
}

TEST_F(TaskRegistryTest, CgroupWithoutProcsFileIsSkipped) {
    fs::create_directories(cgroup_dir_ / "empty.slice");

    TaskRegistry registry(bpf_loader_);
    ConfigureRegistryPaths(registry);
    registry.register_task("brake_ctrl", 0x1234UL);

    registry.scan_cgroups();
    EXPECT_TRUE(RecordedCalls().empty());
}

TEST_F(TaskRegistryTest, PidWithoutProcTaskDirIsSkipped) {
    CreateCgroup("app.slice", {99999});

    TaskRegistry registry(bpf_loader_);
    ConfigureRegistryPaths(registry);
    registry.register_task("brake_ctrl", 0x1234UL);

    registry.scan_cgroups();
    EXPECT_TRUE(RecordedCalls().empty());
}

TEST_F(TaskRegistryTest, RegistersMatchingSingleTaskWithCgroupInode) {
    const uint64_t expected_cg_id = CreateCgroup("rt.slice", {4200});
    CreateProcThread(4200, 4200, "brake_ctrl");

    TaskRegistry registry(bpf_loader_);
    ConfigureRegistryPaths(registry);
    registry.register_task("brake_ctrl", 0xCAFEBABEUL);

    registry.scan_cgroups();

    ASSERT_EQ(RecordedCalls().size(), 1u);
    EXPECT_EQ(RecordedCalls()[0].tid, 4200u);
    EXPECT_EQ(RecordedCalls()[0].meta.task_id_hash, 0xCAFEBABEULL);
    EXPECT_EQ(RecordedCalls()[0].meta.scheduling_type, 0u);
    EXPECT_EQ(RecordedCalls()[0].meta.cgroup_id, expected_cg_id);
}

TEST_F(TaskRegistryTest, MultiThreadProcessRegistersOnlyMatchingThreads) {
    const uint64_t cg_id = CreateCgroup("worker.slice", {5000});
    CreateProcThread(5000, 5000, "main_loop");
    CreateProcThread(5000, 5001, "steer_ctrl");
    CreateProcThread(5000, 5002, "logger");
    CreateProcThread(5000, 5003, "brake_ctrl");

    TaskRegistry registry(bpf_loader_);
    ConfigureRegistryPaths(registry);
    registry.register_task("steer_ctrl", 101UL);
    registry.register_task("brake_ctrl", 202UL);

    registry.scan_cgroups();

    ASSERT_EQ(RecordedCalls().size(), 2u);
    std::map<uint32_t, TaskMeta> by_tid;
    for (const auto& call : RecordedCalls()) {
        by_tid[call.tid] = call.meta;
    }

    ASSERT_EQ(by_tid.count(5001u), 1u);
    EXPECT_EQ(by_tid[5001u].task_id_hash, 101ULL);
    EXPECT_EQ(by_tid[5001u].cgroup_id, cg_id);

    ASSERT_EQ(by_tid.count(5003u), 1u);
    EXPECT_EQ(by_tid[5003u].task_id_hash, 202ULL);
    EXPECT_EQ(by_tid[5003u].cgroup_id, cg_id);

    EXPECT_EQ(by_tid.count(5000u), 0u);
    EXPECT_EQ(by_tid.count(5002u), 0u);
}

TEST_F(TaskRegistryTest, MultipleCgroupsAssignDistinctCgroupIds) {
    const uint64_t cg_a = CreateCgroup("slice_a", {100});
    const uint64_t cg_b = CreateCgroup("slice_b", {200});
    CreateProcThread(100, 101, "task_a");
    CreateProcThread(200, 202, "task_b");

    TaskRegistry registry(bpf_loader_);
    ConfigureRegistryPaths(registry);
    registry.register_task("task_a", 11UL);
    registry.register_task("task_b", 22UL);

    registry.scan_cgroups();

    ASSERT_EQ(RecordedCalls().size(), 2u);
    std::map<uint32_t, TaskMeta> by_tid;
    for (const auto& call : RecordedCalls()) {
        by_tid[call.tid] = call.meta;
    }

    EXPECT_EQ(by_tid.at(101u).task_id_hash, 11ULL);
    EXPECT_EQ(by_tid.at(101u).cgroup_id, cg_a);
    EXPECT_EQ(by_tid.at(202u).task_id_hash, 22ULL);
    EXPECT_EQ(by_tid.at(202u).cgroup_id, cg_b);
    EXPECT_NE(cg_a, cg_b);
}

TEST_F(TaskRegistryTest, RegisterTaskOverwritesPreviousTaskId) {
    CreateCgroup("rt.slice", {600});
    CreateProcThread(600, 600, "control_task");

    TaskRegistry registry(bpf_loader_);
    ConfigureRegistryPaths(registry);
    registry.register_task("control_task", 111UL);
    registry.register_task("control_task", 999UL);

    registry.scan_cgroups();

    ASSERT_EQ(RecordedCalls().size(), 1u);
    EXPECT_EQ(RecordedCalls()[0].meta.task_id_hash, 999ULL);
}

TEST_F(TaskRegistryTest, ScanCgroupsWithNoRegisteredTasksDoesNotInvokeBpfLoader) {
    CreateCgroup("rt.slice", {700});
    CreateProcThread(700, 700, "unrelated_proc");

    TaskRegistry registry(bpf_loader_);
    ConfigureRegistryPaths(registry);

    registry.scan_cgroups();
    EXPECT_TRUE(RecordedCalls().empty());
}

TEST_F(TaskRegistryTest, DefaultSystemCgroupScanDoesNotCrash) {
    TaskRegistry registry(bpf_loader_);
    EXPECT_NO_THROW(registry.scan_cgroups());
    EXPECT_TRUE(RecordedCalls().empty());
}

}  // namespace node
}  // namespace timpani
