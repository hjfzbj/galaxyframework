// utils/cron_parser.hpp
//
// Cron expression parsing and next-trigger computation (server_design.md
// section 3.1, "Cron expression format", exposed via section 6.1 utility
// functions).
//
// Standard 5-field UNIX cron: "minute hour day month weekday".
//   minute  : 0-59
//   hour    : 0-23
//   day     : 1-31
//   month   : 1-12
//   weekday : 0-7 (0 and 7 both denote Sunday)
// Supported token forms per field: "*" wildcard, "*/N" step, "A-B" range,
// "A-B/N" stepped range, "A/N" (from A to the field max, step N), "A" single
// value, and comma lists of any of these ("1,3,5"). Does NOT support seconds
// or the L/W/# extensions.
//
// Pure function: callable from any strand. Cron times are evaluated in the
// process LOCAL time zone (standard UNIX crontab semantics), consistent with
// the rest of the framework's "human-facing" surfaces (log timestamps, startup
// banner). Internal time values remain Unix epoch milliseconds everywhere.
//
// ★全框架时区口径（docs/server_design.md §3.1）：
//   对内（时间值 / epoch ms / steady_clock）—— 与时区无关，不做转换；
//   对外（日志、banner、cron 表达式）—— 本地时区。
// This is an intentional exception to the "use steady_clock for timers" rule:
// cron is calendar-based and computes wall-clock trigger times, never
// elapsed-time / timeout intervals.
#pragma once

#include <cstdint>
#include <string>

#include "galaxy_export.h"

namespace galaxy::core::utils {

// Compute the next trigger time of `cron_expr` strictly after
// `from_timestamp_ms` (a millisecond Unix timestamp). The cron fields are
// interpreted in the process LOCAL time zone; `from_timestamp_ms` and the
// return value are both millisecond Unix timestamps (time-zone independent).
// The search starts at the whole-minute boundary following the minute that
// contains from_timestamp_ms, so if from_timestamp_ms lands exactly on a
// trigger boundary the NEXT trigger is returned (never the current one). The
// result is itself a millisecond Unix timestamp at a minute boundary (seconds
// and sub-second part zero).
//
// Returns 0 on an invalid expression (the caller checks), or when no matching
// time exists within the search cap (~1 year of minutes, i.e. 366*24*60). The
// cap prevents looping forever on impossible schedules such as "0 0 30 2 *"
// (Feb 30); rare-but-valid schedules beyond the cap (e.g. Feb 29 on a far
// leap year) also yield 0.
GALAXY_API std::int64_t get_next_cron_time(const std::string& cron_expr,
                                           std::int64_t from_timestamp_ms);

}  // namespace galaxy::core::utils
