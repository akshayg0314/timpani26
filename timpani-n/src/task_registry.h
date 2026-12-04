// SPDX-FileCopyrightText: Copyright 2026 LG Electronics Inc.
// SPDX-License-Identifier: MIT

#pragma once

#include "bpf_loader.h"
#include <string>
#include <map>

namespace timpani {
namespace node {

class TaskRegistry {
public:
    explicit TaskRegistry(BpfLoader& bpf_loader);
    ~TaskRegistry();

    void scan_cgroups();
    void register_task(const char* comm, unsigned long task_id);

private:
    friend class TaskRegistryTest;
    BpfLoader& bpf_loader_;
    std::map<std::string, unsigned long> expected_tasks_;
    std::string cgroup_base_dir_ = "/sys/fs/cgroup/";
    std::string proc_base_dir_ = "/proc/";
};

} // namespace node
} // namespace timpani
