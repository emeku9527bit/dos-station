/* SPDX-License-Identifier: BSD-2-Clause */
#include <bsd/native32_v2.h>

_Noreturn void bsd32_v2_exit(uint32_t status)
{
    const struct bsd32_v2_exit_request in = {BSD32_V2_HEADER(struct bsd32_v2_exit_request), status, 0};
    bsd32_v2_call(BSD32_V2_SYS_PROCESS_EXIT, &in, sizeof(in), 0, 0);
    __builtin_trap();
}
