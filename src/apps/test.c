#include "../process.h"
#include <string.h>
#include <stdlib.h>

const struct process app_test;

#define DISPLAY_BALL_SIZE 4
#define DISPLAY_BALL_BORDER 1
#define DISPLAY_BALL_FOOTPRINT (DISPLAY_BALL_SIZE + DISPLAY_BALL_BORDER * 2)
#define DISPLAY_FIRE_HEAT 31
#define DISPLAY_FIRE_HEAP 5000

struct display_options
{
    const char *key;
    uint32_t fps;
};

struct display_rate
{
    uint32_t fps;
    uint32_t start;
    uint32_t frames;
    uint32_t display_start;
    bool full;
};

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

static bool display_options(int argc, char **argv, uint32_t fps, struct display_options *options)
{
    *options = (struct display_options){.key = "st7789t3", .fps = fps};
    int index = 2;
    if (argc > 2 && strcmp(argv[1], "5") == 0 && (strcmp(argv[2], "1") == 0 || strcmp(argv[2], "2") == 0))
    {
        index = 3;
    }

    while (index < argc)
    {
        if (index + 2 <= argc && strcmp(argv[index], "--key") == 0 && argv[index + 1][0])
        {
            options->key = argv[index + 1];
            index += 2;
        }

        else if (index + 2 <= argc && strcmp(argv[index], "--fps") == 0 &&
                 process_parse_int(argv[index + 1], &options->fps) && options->fps <= 1000)
        {
            index += 2;
        }

        else
        {
            process_printf(app_test.usage);
            return false;
        }
    }

    return true;
}

static struct shared_region *display_region(const struct display_options *options)
{
    struct shared_region *region = NULL;
    for (unsigned attempt = 0; attempt < 50 && !process_cancelled(); attempt++)
    {
        region = shared_region_lookup(options->key);
        if (region)
        {
            break;
        }

        process_sleep(10);
    }

    if (!region || !region->active || region->format != SHARED_REGION_RGB565 || !region->width || !region->height ||
        region->stride < region->width * 2 || region->stride * region->height > SHARED_REGION_CAPACITY)
    {
        process_printf("test: start st7789t3 first (region '%s' unavailable)\n", options->key);
        return NULL;
    }

    return region;
}

static void display_fill(struct shared_region *region, uint32_t x, uint32_t y, uint32_t width, uint32_t height, uint16_t color)
{
    for (uint32_t row = y; row < y + height; row++)
    {
        for (uint32_t column = x; column < x + width; column++)
        {
            *shared_region_pixel(region, column, row) = color;
        }
    }
}

static bool display_clear(struct shared_region *region)
{
    if (!shared_region_lock(region))
    {
        return false;
    }

    memset(region->pixels, 0, region->stride * region->height);
    struct shared_region_rect full = {.width = region->width, .height = region->height};
    bool dirty = shared_region_dirty(region, &full);
    shared_region_unlock(region);
    return dirty;
}

static void display_rate_init(struct display_rate *rate, struct shared_region *region, uint32_t fps, bool full)
{
    *rate = (struct display_rate){
        .fps = fps,
        .start = kernel_ticks(),
        .display_start = __atomic_load_n(&region->frames, __ATOMIC_ACQUIRE),
        .full = full,
    };
}

static void display_frame(struct display_rate *rate, struct shared_region *region)
{
    rate->frames++;
    uint32_t now = kernel_ticks();
    uint32_t elapsed = now - rate->start;
    if (rate->fps)
    {
        uint32_t target = (uint32_t)((uint64_t)rate->frames * 1000 / rate->fps);
        if (target > elapsed)
        {
            process_sleep(target - elapsed);
        }
    }

    if (elapsed >= 1000)
    {
        uint32_t rendered = (uint32_t)((uint64_t)rate->frames * 1000 / elapsed);
        if (rate->full)
        {
            uint32_t completed = __atomic_load_n(&region->frames, __ATOMIC_ACQUIRE) - rate->display_start;
            uint32_t displayed = (uint32_t)((uint64_t)completed * 1000 / elapsed);
            process_printf("test: render %lu FPS; display %lu FPS\n", (unsigned long)rendered, (unsigned long)displayed);
        }

        else
        {
            process_printf("test: render %lu FPS\n", (unsigned long)rendered);
        }

        rate->start = now;
        rate->frames = 0;
        rate->display_start = __atomic_load_n(&region->frames, __ATOMIC_ACQUIRE);
    }
}

static int ball_test(int argc, char **argv)
{
    struct display_options options;
    if (!display_options(argc, argv, 60, &options))
    {
        return EXIT_FAILURE;
    }

    struct shared_region *region = display_region(&options);
    if (!region)
    {
        return EXIT_FAILURE;
    }

    if (region->width < DISPLAY_BALL_FOOTPRINT || region->height < DISPLAY_BALL_FOOTPRINT)
    {
        process_printf("test: ball needs at least 6x6 pixels\n");
        return EXIT_FAILURE;
    }

    if (!display_clear(region))
    {
        return process_cancelled() ? EXIT_SUCCESS : EXIT_FAILURE;
    }

    static const uint16_t colors[] = {0x07ff, 0xf800, 0x07e0, 0xffe0, 0xf81f};
    int x = 1, y = 1, dx = 2, dy = 1;
    int max_x = region->width - DISPLAY_BALL_FOOTPRINT;
    int max_y = region->height - DISPLAY_BALL_FOOTPRINT;
    unsigned color = 0;
    if (x > max_x)
    {
        x = max_x;
    }

    if (y > max_y)
    {
        y = max_y;
    }

    int old_x = x, old_y = y;
    struct display_rate rate;
    display_rate_init(&rate, region, options.fps, false);
    while (!process_cancelled())
    {
        if (!shared_region_lock(region))
        {
            return process_cancelled() ? EXIT_SUCCESS : EXIT_FAILURE;
        }

        display_fill(region, old_x, old_y, DISPLAY_BALL_FOOTPRINT, DISPLAY_BALL_FOOTPRINT, 0);
        display_fill(region, x, y, DISPLAY_BALL_FOOTPRINT, DISPLAY_BALL_FOOTPRINT, 0);
        display_fill(region, x + DISPLAY_BALL_BORDER, y + DISPLAY_BALL_BORDER, DISPLAY_BALL_SIZE, DISPLAY_BALL_SIZE, colors[color]);
        uint16_t left = old_x < x ? old_x : x;
        uint16_t top = old_y < y ? old_y : y;
        uint16_t right = old_x > x ? old_x : x;
        uint16_t bottom = old_y > y ? old_y : y;
        struct shared_region_rect dirty = {
            .x = left,
            .y = top,
            .width = right - left + DISPLAY_BALL_FOOTPRINT,
            .height = bottom - top + DISPLAY_BALL_FOOTPRINT,
        };
        bool marked = shared_region_dirty(region, &dirty);
        shared_region_unlock(region);
        if (!marked)
        {
            process_printf("test: ball update failed\n");
            return EXIT_FAILURE;
        }

        display_frame(&rate, region);
        old_x = x;
        old_y = y;
        x += dx;
        y += dy;
        if (x < 0 || x > max_x)
        {
            x = x < 0 ? 0 : max_x;
            dx = -dx;
            color = (color + 1) % (sizeof colors / sizeof colors[0]);
        }

        if (y < 0 || y > max_y)
        {
            y = y < 0 ? 0 : max_y;
            dy = -dy;
            color = (color + 1) % (sizeof colors / sizeof colors[0]);
        }
    }

    return EXIT_SUCCESS;
}

static uint32_t fire_random(uint32_t *state)
{
    uint32_t value = *state;
    value ^= value << 13;
    value ^= value >> 17;
    value ^= value << 5;
    *state = value;
    return value;
}

static uint16_t fire_color(uint8_t heat)
{
    static const uint16_t palette[] = {
        0x0000,
        0x0800,
        0x1000,
        0x1800,
        0x2000,
        0x2800,
        0x3000,
        0x3800,
        0x4000,
        0x4800,
        0x5000,
        0x5800,
        0x6000,
        0x6800,
        0x7000,
        0x7800,
        0x8000,
        0x9000,
        0xa000,
        0xb000,
        0xc000,
        0xd000,
        0xe000,
        0xf000,
        0xf800,
        0xf920,
        0xfa40,
        0xfb60,
        0xfc80,
        0xfda0,
        0xffe0,
        0xffff,
    };
    return palette[heat > DISPLAY_FIRE_HEAT ? DISPLAY_FIRE_HEAT : heat];
}

static void fire_step(uint8_t *heat, uint32_t width, uint32_t height, uint32_t *random)
{
    for (uint32_t y = 0; y + 1 < height; y++)
    {
        for (uint32_t x = 0; x < width; x++)
        {
            uint32_t value = fire_random(random);
            int source = (int)x + (int)(value % 3) - 1;
            if (source < 0)
            {
                source = 0;
            }

            if (source >= (int)width)
            {
                source = width - 1;
            }

            uint8_t below = heat[(y + 1) * width + source];
            heat[y * width + x] = below > 0 && (value & 1u) ? below - 1 : below;
        }
    }
}

static void fire_render(struct shared_region *region, const uint8_t *heat, uint32_t width, uint32_t height, uint32_t scale)
{
    for (uint32_t y = 0; y < height; y++)
    {
        uint32_t rows = region->height - y * scale;
        if (rows > scale)
        {
            rows = scale;
        }

        for (uint32_t x = 0; x < width; x++)
        {
            uint32_t columns = region->width - x * scale;
            if (columns > scale)
            {
                columns = scale;
            }

            display_fill(region, x * scale, y * scale, columns, rows, fire_color(heat[y * width + x]));
        }
    }
}

static int fire_test(int argc, char **argv)
{
    struct display_options options;
    if (!display_options(argc, argv, 30, &options))
    {
        return EXIT_FAILURE;
    }

    struct shared_region *region = display_region(&options);
    if (!region)
    {
        return EXIT_FAILURE;
    }

    uint32_t scale = 4;
    uint32_t width = (region->width + scale - 1) / scale;
    uint32_t height = (region->height + scale - 1) / scale;
    if (width * height > DISPLAY_FIRE_HEAP)
    {
        scale = 5;
        width = (region->width + scale - 1) / scale;
        height = (region->height + scale - 1) / scale;
    }

    if (width < 2 || height < 2)
    {
        process_printf("test: fire needs at least 8x8 pixels\n");
        return EXIT_FAILURE;
    }

    uint8_t *heat = kernel_malloc(width * height);
    if (!heat)
    {
        process_printf("test: not enough process heap for fire\n");
        return EXIT_FAILURE;
    }

    memset(heat, 0, width * height);
    memset(heat + (height - 1) * width, DISPLAY_FIRE_HEAT, width);
    if (!display_clear(region))
    {
        kernel_free(heat);
        return process_cancelled() ? EXIT_SUCCESS : EXIT_FAILURE;
    }

    uint32_t random = 0x12345678u;
    struct shared_region_rect full = {.width = region->width, .height = region->height};
    struct display_rate rate;
    display_rate_init(&rate, region, options.fps, true);
    while (!process_cancelled())
    {
        if (!shared_region_lock(region))
        {
            kernel_free(heat);
            return process_cancelled() ? EXIT_SUCCESS : EXIT_FAILURE;
        }

        fire_step(heat, width, height, &random);
        fire_render(region, heat, width, height, scale);
        bool dirty = shared_region_dirty(region, &full);
        shared_region_unlock(region);
        if (!dirty)
        {
            kernel_free(heat);
            process_printf("test: fire update failed\n");
            return EXIT_FAILURE;
        }

        display_frame(&rate, region);
    }

    kernel_free(heat);
    return EXIT_SUCCESS;
}

static int main(int argc, char **argv)
{
    if (argc <= 1)
    {
        process_printf(app_test.usage);
        return EXIT_FAILURE;
    }

    if (strcmp(argv[1], "publish") == 0)
    {
        return publish_test();
    }

    if (strcmp(argv[1], "5") == 0)
    {
        if (argc > 2 && strcmp(argv[2], "1") == 0)
        {
            return ball_test(argc, argv);
        }

        if (argc > 2 && strcmp(argv[2], "2") == 0)
        {
            return fire_test(argc, argv);
        }

        if (argc == 2 || (argc > 2 && strcmp(argv[2], "--key") == 0))
        {
            return ball_test(argc, argv);
        }

        process_printf(app_test.usage);
        return EXIT_FAILURE;
    }

    if (strcmp(argv[1], "5.1") == 0)
    {
        return ball_test(argc, argv);
    }

    if (strcmp(argv[1], "5.2") == 0)
    {
        return fire_test(argc, argv);
    }

    uint32_t id = 0;
    if (!process_parse_int(argv[1], &id))
    {
        process_printf(app_test.usage);
        return EXIT_FAILURE;
    }

    switch (id)
    {
    case 0:
        process_printf("Testing stack overflow\n");
        process_printf("Kernel Error! not caught: %d\n", overflow(0));
        break;

    case 1:
        process_printf("Testing illegal memory access\n");
        process_printf("Kernel Error! not caught: %08lx\n", (unsigned long)illegal_read());
        break;

    case 2:
        process_printf("Testing division by zero\n");
        process_printf("Kernel Error! not caught: %d\n", divide_by_zero());
        break;

    case 3:
        process_printf("Testing publishing values to shared memory, see 'shared'\n");
        return publish_test();

    case 4:
    {
        if (argc == 2)
        {
            id = 255;
        }

        else if (argc != 3 || !process_parse_int(argv[2], &id) || id > 255)
        {
            process_printf(app_test.usage);
            return EXIT_FAILURE;
        }

        process_printf("Testing st7789t3 brightness: %lu (Use argument 3 to set brightness 0-255)\n", (unsigned long)id);

        uint8_t brightness = (uint8_t)id;
        if (shared_publish_result("st7789t3:brightness", &brightness, sizeof brightness) != SHARED_OK)
        {
            process_printf("test: start st7789t3 first\n");
            return EXIT_FAILURE;
        }
    }

    break;

    default:
        process_printf(app_test.usage);
        return EXIT_FAILURE;
    }

    return EXIT_SUCCESS;
}

const struct process app_test = {
    .name = "test",
    .help = "Internal CPU/Kernel testing use",
    .usage = "usage: test <0|1|2|3|publish|4 [0-255]|5 [1|2]>\n"
             "    test 5 1 [--key <display>] [--fps <0|1-1000>]  bouncing square (default 60)\n"
             "    test 5 2 [--key <display>] [--fps <0|1-1000>]  Doom-style fire (default 30; 0 uncapped)\n",
    .entry = main,
};
