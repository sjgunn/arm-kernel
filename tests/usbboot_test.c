#include <assert.h>
#include <setjmp.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#define main usbboot_main
#include "../src/apps/usbboot.c"
#undef main

static bool slept, reset;
static char output[100];
static jmp_buf reset_point;

void process_printf(const char *format, ...)
{
    va_list args;
    va_start(args, format);
    vsnprintf(output, sizeof output, format, args);
    va_end(args);
}

void process_sleep(uint32_t ms)
{
    assert(ms == 20 && !reset);
    slept = true;
}

void kernel_usbboot(void)
{
    assert(slept);
    reset = true;
    longjmp(reset_point, 1);
}

int main(void)
{
    char *args[] = {"usbboot", "extra"};
    struct process_context context = {.argc = 2, .argv = args};
    app_usbboot.entry(context.argc, context.argv);
    assert(strcmp(output, "usage: usbboot\n") == 0 && !slept && !reset);
    context.argc = 1;
    if (setjmp(reset_point) == 0)
    {
        app_usbboot.entry(context.argc, context.argv);
    }

    assert(strcmp(output, "entering USB boot mode...\n") == 0 && slept && reset && !app_usbboot.shell);
    puts("usbboot tests passed");
}
