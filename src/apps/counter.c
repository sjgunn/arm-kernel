#include <string.h>
#include <stdlib.h>
#include "stdio.h"
#include "../process.h"

static int main(int argc, char **argv)
{
    uint32_t period = 1000;
    if (argc > 1)
    {
        process_parse_int(argv[1], &period);
    }

    uint32_t count = 0;

    uint32_t pid = process_id();
    char key[25];
    snprintf(key, sizeof key, "counter_pid:%lu", pid);

    if (shared_register_result(key, SHARED_TYPE_U32, sizeof count) != SHARED_OK)
    {
        process_printf("Shared counter registration failed\n");
        return EXIT_FAILURE;
    }

    while (!process_cancelled())
    {
        process_printf("counter %lu\n", ++count);
        shared_publish_result(key, &count, sizeof count);
        process_sleep(period);
    }

    return EXIT_SUCCESS;
}

const struct process app_counter = {
    .name = "counter",
    .help = "Counts periodically based on the specified period in milliseconds, saving the count in shared memory",
    .usage = "usage: counter [period_ms]\n",
    .stack_size = 1024,
    .entry = main};
