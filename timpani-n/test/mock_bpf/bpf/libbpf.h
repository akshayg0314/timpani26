// SPDX-FileCopyrightText: Copyright 2026 LG Electronics Inc.
// SPDX-License-Identifier: MIT

#pragma once

#include <cstddef>

#ifdef __cplusplus
extern "C" {
#endif

struct bpf_map {
    int dummy;
};

struct ring_buffer {
    int dummy;
};

struct ring_buffer_opts {
    size_t sz;
};

typedef int (*ring_buffer_sample_fn)(void* ctx, void* data, size_t size);

int bpf_map__fd(const struct bpf_map* map);
struct ring_buffer* ring_buffer__new(int map_fd,
                                     ring_buffer_sample_fn sample_cb,
                                     void* ctx,
                                     const struct ring_buffer_opts* opts);
int ring_buffer__poll(struct ring_buffer* rb, int timeout_ms);
void ring_buffer__free(struct ring_buffer* rb);

#ifdef __cplusplus
}
#endif
