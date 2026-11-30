#pragma once
// Minimal thread-safe logger: BQ_LOG_INFO("net", "client {} connected", id);
#include <format>
#include <string_view>
#include <utility>

namespace bq::log {

enum class Level { Trace, Debug, Info, Warn, Error };

void setMinLevel(Level level);
Level minLevel();
void write(Level level, std::string_view tag, std::string_view message);

template <class... Args>
void print(Level level, std::string_view tag, std::format_string<Args...> fmt, Args&&... args) {
    if (level < minLevel()) return;
    write(level, tag, std::format(fmt, std::forward<Args>(args)...));
}

} // namespace bq::log

#define BQ_LOG_TRACE(tag, ...) ::bq::log::print(::bq::log::Level::Trace, tag, __VA_ARGS__)
#define BQ_LOG_DEBUG(tag, ...) ::bq::log::print(::bq::log::Level::Debug, tag, __VA_ARGS__)
#define BQ_LOG_INFO(tag, ...)  ::bq::log::print(::bq::log::Level::Info,  tag, __VA_ARGS__)
#define BQ_LOG_WARN(tag, ...)  ::bq::log::print(::bq::log::Level::Warn,  tag, __VA_ARGS__)
#define BQ_LOG_ERROR(tag, ...) ::bq::log::print(::bq::log::Level::Error, tag, __VA_ARGS__)
