/*
 * Copyright (C) 2025-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#define SIZE 128

kernel void spill_test(global const int *in, global int *out,
                       global const uint *offset) {
  int data[SIZE];
#pragma unroll
  for (int i = 0; i < SIZE; i++) {
    data[i] = in[get_global_id(0) + offset[i]];
  }

  int sum = 0;
#pragma unroll
  for (int i = 0; i < SIZE; i++) {
    sum += data[i] * i;
  }
  out[get_global_id(0) * 2] = sum;

  const int mask = offset[SIZE];
  sum = 0;
#pragma unroll
  for (int i = 0; i < SIZE; i++) {
    sum += (data[i] ^ mask) * (data[i] ^ mask);
  }
  out[get_global_id(0) * 2 + 1] = sum;
}
