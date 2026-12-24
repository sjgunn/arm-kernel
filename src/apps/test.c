#include "../process.h"
#include <string.h>
#include <stdlib.h>

const struct process app_test;

static __attribute__((noinline)) int overflow(unsigned depth)
{
    volatile uint32_t frame[32];
    unsigned index = depth % (sizeof frame / sizeof frame[0]);
    frame[index] = depth;
    if (depth < 128)
    {
        int result = overflow(depth + 1);
        if (frame[index] != depth)
        {
            process_printf("test: stack frame corrupted\n");
        }

        return result;
    }

    if (frame[index] != depth)
    {
        process_printf("test: stack frame corrupted\n");
    }

    return 0;
}

static uint32_t illegal_read(void)
{
#if defined(__arm__)
    // The RAM vector table belongs to the kernel, not to a process.
    volatile const uint32_t *address = (volatile const uint32_t *)0x20000000u;
    return *address;
#else
    return 0;
#endif
}

static int divide_by_zero(void)
{
    volatile int numerator = 1;
    volatile int denominator = 0;
#if defined(__arm__)
    int result;
    __asm volatile("sdiv %0, %1, %2" : "=r"(result) : "r"(numerator), "r"(denominator));
    return result;
#else
    return denominator ? numerator / denominator : 0;
#endif
}

static int publish_test(void)
{
    uint32_t number = 0x12345678u;
    float floating = 3.5f;
    static const char text[] = "hello shared";
    static const uint8_t can[] = {0x01, 0x23, 0x45, 0x67, 0x89, 0xab, 0xcd, 0xef};
    static const uint8_t oversized[] = {0, 1, 2, 3, 4, 5, 6, 7, 8};
    if (shared_register_result("test.u32", SHARED_TYPE_U32, 0) != SHARED_OK ||
        shared_register_result("test.string", SHARED_TYPE_STRING, 32) != SHARED_OK ||
        shared_register_result("test.float", SHARED_TYPE_F32, 0) != SHARED_OK ||
        shared_register_result("can.rx", SHARED_TYPE_BYTES, 8) != SHARED_OK)
    {
        process_printf("shared publish test: registration failed\n");
        return EXIT_FAILURE;
    }

    if (shared_publish_result("test.u32", &number, sizeof number) != SHARED_OK ||
        shared_publish_result("test.string", text, sizeof text - 1) != SHARED_OK ||
        shared_publish_result("test.float", &floating, sizeof floating) != SHARED_OK ||
        shared_publish_result("can.rx", can, sizeof can) != SHARED_OK)
    {
        process_printf("shared publish test: publication failed\n");
        return EXIT_FAILURE;
    }

    if (shared_publish_result("can.rx", oversized, sizeof oversized) != SHARED_TOO_LARGE)
    {
        process_printf("shared publish test: oversized value was accepted\n");
        return EXIT_FAILURE;
    }

    uint8_t buffer[SHARED_VALUE_HEADER_SIZE + 8] __attribute__((aligned(8)));
    struct shared_memory_value *value = (struct shared_memory_value *)buffer;
    if (shared_read_result("can.rx", value, sizeof buffer) != SHARED_OK ||
        value->len != sizeof can || memcmp(value->value, can, sizeof can) != 0)
    {
        process_printf("shared publish test: readback failed\n");
        return EXIT_FAILURE;
    }

    process_printf("shared publish test: ok (index %u, count %lu; oversized value rejected)\n",
                   (unsigned)value->index, (unsigned long)value->count);
    return EXIT_SUCCESS;
}

static int main(int argc, char **argv)
{
    uint32_t id = 0;
    if (argc == 2 && strcmp(argv[1], "publish") == 0)
    {
        return publish_test();
    }

    if (argc != 2 || (strcmp(argv[1], "0") != 0 && !process_parse_int(argv[1], &id)))
    {
        process_printf(app_test.usage);
        return EXIT_FAILURE;
    }

    switch (id)
    {
    case 0:
        process_printf("Testing stack overflow\n");
        process_printf("Error not caught: %d\n", overflow(0));
        break;

    case 1:
        process_printf("Testing illegal memory access\n");
        process_printf("Error not caught: %08lx\n", (unsigned long)illegal_read());
        break;

    case 2:
        process_printf("Testing division by zero\n");
        process_printf("Error not caught: %d\n", divide_by_zero());
        break;

    case 3:
        return publish_test();

    default:
        process_printf(app_test.usage);
        return EXIT_FAILURE;
    }

    return EXIT_SUCCESS;
}

const struct process app_test = {
    .name = "test",
    .help = "Internal CPU/Kernel testing use; 3/publish tests shared values",
    .usage = "usage: test <0|1|2|3|publish>\n",
    .entry = main,
};
