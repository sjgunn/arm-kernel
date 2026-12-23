#include "../process.h"
#include "blink_hw.h"

#include "../kernel.h"

struct blink_state
{
    struct kernel_mutex guard;
    struct kernel_semaphore signal;
    uint32_t owner;
    volatile uint32_t generation;
    volatile bool pending;
    int32_t alarm;
    bool active;
    bool on;
};

static struct blink_state blink;

int64_t blink_alarm_fired(uint32_t generation)
{
    if (generation != blink.generation)
    {
        return 0;
    }

    blink.pending = false;
    kernel_semaphore_signal(&blink.signal);
    return 0; // one-shot: a forced kill leaves at most one pending callback
}

static bool schedule(uint32_t period)
{
    blink.pending = true;
    blink.alarm = blink_alarm_schedule(period, blink.generation);
    if (blink.alarm < 0)
    {
        blink.pending = false;
        return false;
    }

    return true;
}

static void cancel_alarm(void)
{
    if (blink.pending)
    {
        blink_alarm_cancel(blink.alarm);
    }

    blink.pending = false;
    blink.alarm = 0;
}

static void drain_signals(void)
{
    while (kernel_semaphore_try_wait(&blink.signal))
    {
    }
}

static void cleanup(void)
{

    uint32_t id = thread_current_id();
    kernel_mutex_lock(&blink.guard);
    if (blink.active && blink.owner == id)
    {
        cancel_alarm();
        blink.generation++;
        drain_signals();
        blink_led_set(false);
        blink.active = false;
        blink.owner = 0;
    }

    kernel_mutex_unlock(&blink.guard);
}

static int main(int argc, char **argv)
{
    uint32_t period = 250;

    if (argc >= 2 && !process_parse_int(argv[1], &period))
    {
        process_printf("%s", process_blink.usage);
        return 0;
    }

    kernel_mutex_lock(&blink.guard);
    if (blink.active && thread_exists(blink.owner))
    {
        uint32_t owner = blink.owner;
        kernel_mutex_unlock(&blink.guard);
        process_printf("blink already running (tid %lu)\n", (unsigned long)owner);
        return 0;
    }

    if (blink.active)
    {
        cancel_alarm();
    }

    blink.generation++;
    drain_signals();
    if (!blink_led_init())
    {
        kernel_mutex_unlock(&blink.guard);
        process_printf("blink: board has no GPIO LED\n");
        return 0;
    }

    blink_led_set(false);
    blink.on = false;
    blink.owner = thread_current_id();
    blink.active = true;

    if (!schedule(period))
    {
        blink.active = false;
        blink.owner = 0;
        kernel_mutex_unlock(&blink.guard);
        process_printf("blink: no alarm available\n");
        return 0;
    }

    kernel_mutex_unlock(&blink.guard);

    for (;;)
    {
        if (!kernel_semaphore_wait_cancelable(&blink.signal))
        {
            return 0;
        }

        if (process_cancelled())
        {
            return 0;
        }

        kernel_mutex_lock(&blink.guard);
        if (blink.active && blink.owner == thread_current_id())
        {
            blink.on = !blink.on;
            blink_led_set(blink.on);

            process_printf("blink: LED %s\n", blink.on ? "on" : "off");

            if (!schedule(period))
            {
                kernel_mutex_unlock(&blink.guard);
                process_printf("blink: no alarm available\n");
                return 0;
            }
        }

        kernel_mutex_unlock(&blink.guard);
    }
}

const struct process process_blink = {
    .name = "blink",
    .help = "[period_ms]: toggle the on-board LED",
    .usage = "usage: blink [period_ms 1-60000]\n  default: 250 ms; one instance at a time\n",
    .entry = main,
    .cleanup = cleanup,
};
