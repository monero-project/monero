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

/** @file Crypto operations for Selene-383 curve
 * See: https://github.com/monero-project/research-lab/issues/170#issuecomment-7460817857
 */

#pragma once

/* local headers */

/* third party headers */

/* standard headers */
#include <stdint.h>

/* forward declarations */

#ifdef __cplusplus
namespace crypto {
extern "C" {
#endif

#define SELENE_383_BYTES 48

typedef unsigned char sel383_byte;

struct sel383_fe
{
    /* limbs and stuff here */
    uint64_t ignore_plz[6];
};
typedef struct sel383_fe sel383_fe;

struct sel383_ge
{
    sel383_fe x;
    sel383_fe y;
};
typedef struct sel383_ge sel383_ge;

struct sel383_ge_pj
{
    sel383_fe X; /* x = X / Z */
    sel383_fe Y; /* y = Y / Z */
    sel383_fe Z; /* Z != 1 */
};
typedef struct sel383_ge_pj sel383_ge_pj;

typedef sel383_byte sel383_scalar[SELENE_383_BYTES];

/* field operations */
int sel383_fe_from_bytes_vartime(sel383_fe*, const sel383_byte[SELENE_383_BYTES]);
void sel383_fe_to_bytes(sel383_byte[SELENE_383_BYTES], const sel383_fe*);
int sel383_fe_equals(const sel383_fe*, const sel383_fe*);
void sel383_fe_0(sel383_fe*);
void sel383_fe_1(sel383_fe*);
void sel383_fe_reduce_vartime(sel383_fe*);
void sel383_fe_add_unreduced(sel383_fe*, const sel383_fe*, const sel383_fe*);
void sel383_fe_sub_unreduced(sel383_fe*, const sel383_fe*, const sel383_fe*);
void sel383_fe_neg(sel383_fe*, const sel383_fe*);
void sel383_fe_mul(sel383_fe*, const sel383_fe*, const sel383_fe*);
void sel383_fe_sq(sel383_fe*, const sel383_fe*);
int sel383_fe_invert(sel383_fe*, const sel383_fe*);
int sel383_fe_batch_invert(sel383_fe* __restrict,
    const sel383_fe* __restrict, unsigned int);

/* group operations */
int sel383_ge_from_bytes_vartime(sel383_ge*, const sel383_byte[SELENE_383_BYTES]);
void sel383_ge_to_bytes(sel383_byte[SELENE_383_BYTES], const sel383_ge*);
void sel383_ge_pj_compress(sel383_ge*, const sel383_ge_pj*);
void sel383_ge_to_pj(sel383_ge_pj*, const sel383_ge*);
void sel383_ge_pj_add(sel383_ge_pj*, const sel383_ge_pj*, const sel383_ge_pj*);
void sel383_ge_pj_sub(sel383_ge_pj*, const sel383_ge_pj*, const sel383_ge_pj*);
void sel383_ge_pj_dbl(sel383_ge_pj*, const sel383_ge_pj*);
void sel383_ge_pj_neg(sel383_ge_pj*, const sel383_ge_pj*);
void sel383_ge_pj_scalarmult(sel383_ge_pj*,
    const sel383_scalar, const sel383_ge_pj*);
void sel383_ge_pj_scalarmult_g(sel383_ge_pj*,
    const sel383_scalar);
void sel383_ge_pj_scalarmult_t(sel383_ge_pj*,
    const sel383_scalar);
void sel383_ge_pj_scalarmult_gt(sel383_ge_pj*,
    const sel383_scalar, const sel383_scalar);
int sel383_ge_pj_is_point_at_infinity_vartime(const sel383_ge_pj*);

/* scalar operations */
void sel383_sc_0(sel383_scalar);
void sel383_sc_1(sel383_scalar);
void sel383_sc_reduce48(sel383_scalar, const sel383_byte[SELENE_383_BYTES]);
void sel383_sc_reduce96(sel383_scalar, const sel383_byte[2 * SELENE_383_BYTES]);
void sel383_sc_add(sel383_scalar, const sel383_scalar, const sel383_scalar);
void sel383_sc_sub(sel383_scalar, const sel383_scalar, const sel383_scalar);
void sel383_sc_mulsub(sel383_scalar, const sel383_scalar, const sel383_scalar, const sel383_scalar);
void sel383_sc_mul(sel383_scalar, const sel383_scalar, const sel383_scalar);
void sel383_sc_muladd(sel383_scalar, const sel383_scalar, const sel383_scalar, const sel383_scalar);
int sel383_sc_check(const sel383_scalar);
int sel383_sc_isnonzero(const sel383_scalar);

#ifdef __cplusplus
} /* extern "C" */
} /* namespace crypto */
#endif
