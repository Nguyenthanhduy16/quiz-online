#include "quiz/log.h"
#include "quiz/common.h"

#include <stdarg.h>
#include <stdio.h>

static FILE *log_file = NULL;

int log_open(const char *path)
{
    log_file = fopen(path, "a");
    return log_file == NULL ? -1 : 0;
}

void log_close(void)
{
    if (log_file != NULL) {
        fclose(log_file);
        log_file = NULL;
    }
}

void log_write(const char *level, const char *event, const char *format, ...)
{
    if (log_file == NULL) {
        return;
    }
    fprintf(log_file, "%lld %s %s", (long long)wall_ms(), level, event);
    if (format != NULL) {
        va_list args;
        va_start(args, format);
        fputc(' ', log_file);
        vfprintf(log_file, format, args);
        va_end(args);
    }
    fputc('\n', log_file);
    if (fflush(log_file) == EOF) {
        perror("Write log");   // lỗi ghi log không làm dừng server
    }
}
