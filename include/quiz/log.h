// Ghi log hoạt động: mỗi sự kiện một dòng "<time_ms> <LEVEL> <EVENT> key=value ...".
#ifndef QUIZ_LOG_H
#define QUIZ_LOG_H

int log_open(const char *path);   // 0 nếu thành công
void log_close(void);

// level là "INFO" hoặc "WARN". format là phần key=value, có thể NULL.
void log_write(const char *level, const char *event, const char *format, ...)
    __attribute__((format(printf, 3, 4)));

#endif
