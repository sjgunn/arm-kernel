#ifndef APP_FORMAT_H
#define APP_FORMAT_H

#include <stddef.h>
#include <string.h>

static inline void fit_text(char *out, size_t size, const char *text)
{
    if (size < 4)
    {
        if (size)
        {
            out[0] = '\0';
        }

        return;
    }

    size_t length = strlen(text);
    if (length < size)
    {
        memcpy(out, text, length + 1);
    }

    else
    {
        memcpy(out, text, size - 4);
        memcpy(out + size - 4, "...", 4);
    }
}

#endif
