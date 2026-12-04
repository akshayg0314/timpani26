// SPDX-FileCopyrightText: Copyright 2026 LG Electronics Inc.
// SPDX-License-Identifier: MIT

#pragma once

#include <bpf/libbpf.h>

#ifdef __cplusplus
extern "C" {
#endif

struct schedstat_bpf {
    struct {
        struct bpf_map* buffer;
        struct bpf_map* pid_filter_map;
    } maps;
};

struct schedstat_bpf* schedstat_bpf__open(void);
int schedstat_bpf__load(struct schedstat_bpf* obj);
int schedstat_bpf__attach(struct schedstat_bpf* obj);
void schedstat_bpf__destroy(struct schedstat_bpf* obj);

#ifdef __cplusplus
}
#endif
