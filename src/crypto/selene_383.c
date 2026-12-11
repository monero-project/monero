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

/* paired header */
#include "selene_383.h"

/* local headers */

/* third party headers */

/* standard headers */

/*----------------------------------------------------------------------------*/
int sel383_fe_from_bytes_vartime(sel383_fe *f,
    const sel383_byte bytes[SELENE_383_BYTES])
{
    return 0;
}
/*----------------------------------------------------------------------------*/
void sel383_fe_to_bytes(sel383_byte bytes[SELENE_383_BYTES], const sel383_fe *f)
{

}
/*----------------------------------------------------------------------------*/
int sel383_fe_equals(const sel383_fe *f, const sel383_fe *g)
{
    return 0;
}
/*----------------------------------------------------------------------------*/
void sel383_fe_0(sel383_fe *f)
{

}
/*----------------------------------------------------------------------------*/
void sel383_fe_1(sel383_fe *f)
{

}
/*----------------------------------------------------------------------------*/
void sel383_fe_reduce_vartime(sel383_fe *f)
{

}
/*----------------------------------------------------------------------------*/
void sel383_fe_add_unreduced(sel383_fe *f,
    const sel383_fe *a,
    const sel383_fe *b)
{

}
/*----------------------------------------------------------------------------*/
void sel383_fe_sub_unreduced(sel383_fe *f,
    const sel383_fe *a,
    const sel383_fe *b)
{

}
/*----------------------------------------------------------------------------*/
void sel383_fe_neg(sel383_fe *f, const sel383_fe *a)
{

}
/*----------------------------------------------------------------------------*/
void sel383_fe_mul(sel383_fe *f, const sel383_fe *a, const sel383_fe *b)
{

}
/*----------------------------------------------------------------------------*/
void sel383_fe_sq(sel383_fe *f, const sel383_fe *a)
{

}
/*----------------------------------------------------------------------------*/
int sel383_fe_invert(sel383_fe *f, const sel383_fe *a)
{
    return 0;
}
/*----------------------------------------------------------------------------*/
int sel383_fe_batch_invert(sel383_fe* __restrict out,
    const sel383_fe* __restrict in, const unsigned int n)
{
    return 0;
}
/*----------------------------------------------------------------------------*/
int sel383_ge_from_bytes_vartime(sel383_ge *P,
    const sel383_byte bytes[SELENE_383_BYTES])
{
    return 0;
}
/*----------------------------------------------------------------------------*/
void sel383_ge_to_bytes(sel383_byte bytes[SELENE_383_BYTES], const sel383_ge *P)
{

}
/*----------------------------------------------------------------------------*/
void sel383_ge_pj_compress(sel383_ge *P, const sel383_ge_pj *A)
{

}
/*----------------------------------------------------------------------------*/
void sel383_ge_to_pj(sel383_ge_pj *P, const sel383_ge *A)
{

}
/*----------------------------------------------------------------------------*/
void sel383_ge_pj_add(sel383_ge_pj *P,
    const sel383_ge_pj *A,
    const sel383_ge_pj *B)
{

}
/*----------------------------------------------------------------------------*/
void sel383_ge_pj_sub(sel383_ge_pj *P,
    const sel383_ge_pj *A,
    const sel383_ge_pj *B)
{

}
/*----------------------------------------------------------------------------*/
void sel383_ge_pj_dbl(sel383_ge_pj *P, const sel383_ge_pj *A)
{

}
/*----------------------------------------------------------------------------*/
void sel383_ge_pj_neg(sel383_ge_pj *P, const sel383_ge_pj *A)
{

}
/*----------------------------------------------------------------------------*/
void sel383_ge_pj_scalarmult(sel383_ge_pj *P,
    const sel383_scalar s,
    const sel383_ge_pj *A)
{

}
/*----------------------------------------------------------------------------*/
void sel383_ge_pj_scalarmult_g(sel383_ge_pj *P, const sel383_scalar x)
{

}
/*----------------------------------------------------------------------------*/
void sel383_ge_pj_scalarmult_t(sel383_ge_pj *P, const sel383_scalar y)
{

}
/*----------------------------------------------------------------------------*/
void sel383_ge_pj_scalarmult_gt(sel383_ge_pj *P,
    const sel383_scalar x,
    const sel383_scalar y)
{

}
/*----------------------------------------------------------------------------*/
int sel383_ge_pj_is_point_at_infinity_vartime(const sel383_ge_pj *P)
{
    return 0;
}
/*----------------------------------------------------------------------------*/
void sel383_sc_0(sel383_scalar s)
{

}
/*----------------------------------------------------------------------------*/
void sel383_sc_1(sel383_scalar s)
{

}
/*----------------------------------------------------------------------------*/
void sel383_sc_reduce48(sel383_scalar s,
    const sel383_byte bytes[SELENE_383_BYTES])
{

}
/*----------------------------------------------------------------------------*/
void sel383_sc_reduce96(sel383_scalar s,
    const sel383_byte bytes[2 * SELENE_383_BYTES])
{

}
/*----------------------------------------------------------------------------*/
void sel383_sc_add(sel383_scalar s,
    const sel383_scalar a,
    const sel383_scalar b)
{

}
/*----------------------------------------------------------------------------*/
void sel383_sc_sub(sel383_scalar s,
    const sel383_scalar a,
    const sel383_scalar b)
{

}
/*----------------------------------------------------------------------------*/
void sel383_sc_mulsub(sel383_scalar s,
    const sel383_scalar a,
    const sel383_scalar b,
    const sel383_scalar c)
{

}
/*----------------------------------------------------------------------------*/
void sel383_sc_mul(sel383_scalar s,
    const sel383_scalar a,
    const sel383_scalar b)
{

}
/*----------------------------------------------------------------------------*/
void sel383_sc_muladd(sel383_scalar s,
    const sel383_scalar a,
    const sel383_scalar b,
    const sel383_scalar c)
{

}
/*----------------------------------------------------------------------------*/
int sel383_sc_check(const sel383_scalar s)
{
    return 0;
}
/*----------------------------------------------------------------------------*/
int sel383_sc_isnonzero(const sel383_scalar s)
{
    return 0;
}
/*----------------------------------------------------------------------------*/