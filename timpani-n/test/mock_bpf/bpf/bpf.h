// SPDX-FileCopyrightText: Copyright 2026 LG Electronics Inc.
// SPDX-License-Identifier: MIT

#pragma once

#include <linux/types.h>

#ifdef __cplusplus
extern "C" {
#endif

#ifndef BPF_ANY
#define BPF_ANY 0
#endif

int bpf_map_update_elem(int fd, const void* key, const void* value, __u64 flags);
int bpf_map_delete_elem(int fd, const void* key);

#ifdef __cplusplus
}
#endif
