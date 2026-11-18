// galaxy_core_pch.hpp
//
// Precompiled header for the galaxy_core module (section 9.2 of
// server_design.md). Only stable third-party headers and common base headers
// belong here; business/module headers must not be added.
//
// Stable third-party headers: Boost.Asio/System (header-only), the C++17
// standard library headers used pervasively across core, nlohmann/json
// (config parsing). Boost.Beast is network-layer only (step 4, net module)
// and is intentionally NOT included here to keep the core PCH lean. OpenSSL's
// evolving headers are also NOT included to keep the PCH stable.
#pragma once

// C++17 standard library headers used pervasively across core.
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

// Boost.Asio (header-only): concurrency primitives, strands, timers.
// Boost.Beast is excluded here; it belongs to the net module PCH (step 4).
#include <boost/asio.hpp>

// nlohmann/json: configuration parsing (section 8).
#include <nlohmann/json.hpp>

// Generated framework headers.
#include "galaxy_export.h"
#include "galaxy_version.h"
