#include <assert.h>
#include <stdio.h>

#include "../src/helper.h"

int main(void)
{
    assert(kernel_clock_hz() == SYS_CLK_HZ);
    assert(wait_us_cycles(0) == 0);
    assert(wait_us_cycles(1) == SYS_CLK_HZ / 1000000);
    assert(wait_us_cycles(1000) == SYS_CLK_HZ / 1000);
    assert(wait_us_cycles(UINT32_MAX) == (uint64_t)UINT32_MAX * SYS_CLK_HZ / 1000000);
    puts("helper tests passed");
}
