#ifndef EXT4FUSE_LOG_H
#define EXT4FUSE_LOG_H

#ifndef LOG_MODULE
#define LOG_MODULE __FILE__
#endif

// Initialize logging from the EXT4FUSE_LOG environment variable
void log_init(void);

// write a formatted log message to stderr if level <= configured log level
void log_write(int level, const char *tag, const char *module, int line, const char *fmt, ...)
    __attribute__((format(printf, 5, 6)));

#define LOG_ERR(...)   log_write(1, "ERR", LOG_MODULE, __LINE__, __VA_ARGS__)
#define LOG_WARN(...)  log_write(1, "WARN", LOG_MODULE, __LINE__, __VA_ARGS__)
#define LOG_INFO(...)  log_write(1, "INFO", LOG_MODULE, __LINE__, __VA_ARGS__)
#define LOG_DEBUG(...) log_write(2, "DEBUG", LOG_MODULE, __LINE__, __VA_ARGS__)

#endif
