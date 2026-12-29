// Copyright (c) 2017-2024, The Monero Project
// 
// All rights reserved.
// 
// Redistribution and use in source and binary forms, with or without modification, are
// permitted provided that the following conditions are met:
// 
// 1. Redistributions of source code must retain the above copyright notice, this list of
//    conditions and the following disclaimer.
// 
// 2. Redistributions in binary form must reproduce the above copyright notice, this list
//    of conditions and the following disclaimer in the documentation and/or other
//    materials provided with the distribution.
// 
// 3. Neither the name of the copyright holder nor the names of its contributors may be
//    used to endorse or promote products derived from this software without specific
//    prior written permission.
// 
// THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS" AND ANY
// EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES OF
// MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL
// THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
// SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO,
// PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
// INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT,
// STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF
// THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.

#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <stdint.h>
#include "aligned.h"

static inline int is_power_of_2(size_t n) { return n && (n & (n-1)) == 0; }

#define MAGIC 0xaa0817161500ff81
#define MAGIC_FREED 0xaa0817161500ff82

static void local_abort(const char *msg)
{
  fprintf(stderr, "%s\n", msg);
#ifdef NDEBUG
  _exit(1);
#else
  abort();
#endif
}

typedef struct
{
  uint64_t magic;
  void *raw;
} control;

void *aligned_malloc(size_t bytes, size_t align)
{
  void *raw, *ptr;
  control *ctrl;

  if (!is_power_of_2(align))
    return NULL;
  if (bytes > (size_t)-1 - align)
    return NULL;
  if (bytes + align > (size_t)-1 - sizeof(control))
    return NULL;

  raw = malloc(bytes + sizeof(control) + align);
  if (!raw)
    return NULL;
  ptr = (void*)(((uintptr_t)raw + align + sizeof(control) - 1) & ~(align-1));
  ctrl = ((control*)ptr) - 1;
  ctrl->magic = MAGIC;
  ctrl->raw = raw;
  return ptr;
}

void aligned_free(void *ptr)
{
  if (!ptr)
    return;
  control *ctrl = ((control*)ptr) - 1;
  if (ctrl->magic == MAGIC_FREED)
    local_abort("Double free detected");
  if (ctrl->magic != MAGIC)
    local_abort("Freeing unallocated memory");
  ctrl->magic = MAGIC_FREED;
  free(ctrl->raw);
}
