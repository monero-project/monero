/* Copyright (c) 2026, The Monero Project
 *
 * All rights reserved.
 *
 * Redistribution and use in source and binary forms, with or without modification, are
 * permitted provided that the following conditions are met:
 *
 * 1. Redistributions of source code must retain the above copyright notice, this list of
 *    conditions and the following disclaimer.
 *
 * 2. Redistributions in binary form must reproduce the above copyright notice, this list
 *    of conditions and the following disclaimer in the documentation and/or other
 *    materials provided with the distribution.
 *
 * 3. Neither the name of the copyright holder nor the names of its contributors may be
 *    used to endorse or promote products derived from this software without specific
 *    prior written permission.
 *
 * THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS" AND ANY
 * EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES OF
 * MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL
 * THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
 * SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO,
 * PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
 * INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT,
 * STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF
 * THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
 */

/** @file Monero licensing info fetcher */

#ifndef MONERO_LICENSE_H
#define MONERO_LICENSE_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Each field is a borrowed byte range, valid for the lifetime of the library.
 *  Use its length rather than relying on a trailing NUL.
 */
typedef struct
{
    /** info about source location */
    const char *source_location;
    size_t source_location_len;

    /** Year, year range, comma-separated years or "unknown". */
    const char *year;
    size_t year_len;

    /** copyright holder name */
    const char *holder;
    size_t holder_len;

    /** License text after the first copyright line, including original line endings. */
    const char *text;
    size_t text_len;
} monero_license_entry_t;

/**
 * @brief Return the number of catalog entries, or zero if the catalog is malformed.
 */
size_t monero_license_num(void);

/**
 * @brief Return `idx`-th (0-based) license entry
 * @note Returns a zeroed entry if `idx >= monero_license_num()`.
 */
monero_license_entry_t monero_license_get(size_t idx);

#ifdef __cplusplus
} /* extern "C" */
#endif

#endif /* defined(MONERO_LICENSE_H) */
