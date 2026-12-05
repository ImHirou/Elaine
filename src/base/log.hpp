// SPDX-License-Identifier: GPL-3.0-or-later
// Minimal synchronous logger. Logging is a cold path: never call it per packet or per entity.
#pragma once

namespace base {

enum class LogLevel { Debug, Info, Warn, Error };

void set_log_level(LogLevel level);
// gnu_printf: C99's conversions (%zu, %lld), which is what `printf` means on Linux and what the
// C runtime does on Windows - where the compiler takes `printf` for the conversions of the 1990s.
void log_write(LogLevel level, const char* fmt, ...) __attribute__((format(gnu_printf, 2, 3), cold));
bool log_enabled(LogLevel level);

}  // namespace base

#define LOG_DEBUG(...)                                                         \
    do {                                                                       \
        if (__builtin_expect(::base::log_enabled(::base::LogLevel::Debug), 0)) \
            ::base::log_write(::base::LogLevel::Debug, __VA_ARGS__);           \
    } while (0)
#define LOG_INFO(...) ::base::log_write(::base::LogLevel::Info, __VA_ARGS__)
#define LOG_WARN(...) ::base::log_write(::base::LogLevel::Warn, __VA_ARGS__)
#define LOG_ERROR(...) ::base::log_write(::base::LogLevel::Error, __VA_ARGS__)
