// net/tls_context_manager.cpp
//
// Implementation of the TLS context manager (section 4.4).
#include "tls_context_manager.hpp"

#include <fstream>
#include <stdexcept>
#include <utility>

#include "log/logger.hpp"

namespace galaxy::core::net {

namespace {

// Read a file into a string. Throws std::runtime_error if the file cannot be
// opened or read.
std::string read_file(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) {
        throw std::runtime_error(
            "TlsContextManager: cannot open file: " + path);
    }
    return std::string(std::istreambuf_iterator<char>(f),
                       std::istreambuf_iterator<char>());
}

}  // namespace

std::shared_ptr<boost::asio::ssl::context> TlsContextManager::get_or_create(
    const std::string& cert_path, const std::string& key_path) {
    Key key{cert_path, key_path};

    // Fast path: an identical pair was already loaded.
    {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = cache_.find(key);
        if (it != cache_.end()) {
            LOG_INFO("net") << "TLS context reused for cert=" << cert_path
                            << " key=" << key_path;
            return it->second;
        }
    }

    // Read files and build the context outside the lock so a slow disk does
    // not block other lookups. If a concurrent caller wins the race and
    // inserts the same key first, the loser's freshly built context is
    // discarded and the existing one is returned (dedup below).
    std::string cert = read_file(cert_path);
    std::string pkey = read_file(key_path);

    // tlsv12_server sets the minimum protocol version to TLSv1.2; the explicit
    // no_* options additionally disable the legacy protocols for defense in
    // depth. single_dh_use enforces ephemeral DH keys per connection.
    auto ctx = std::make_shared<boost::asio::ssl::context>(
        boost::asio::ssl::context::tlsv12_server);
    ctx->set_options(
        boost::asio::ssl::context::default_workarounds |
        boost::asio::ssl::context::no_sslv2 |
        boost::asio::ssl::context::no_sslv3 |
        boost::asio::ssl::context::no_tlsv1 |
        boost::asio::ssl::context::no_tlsv1_1 |
        boost::asio::ssl::context::single_dh_use);
    ctx->use_certificate_chain(
        boost::asio::buffer(cert.data(), cert.size()));
    ctx->use_private_key(
        boost::asio::buffer(pkey.data(), pkey.size()),
        boost::asio::ssl::context::pem);

    std::lock_guard<std::mutex> lock(mutex_);
    auto it = cache_.find(key);
    if (it != cache_.end()) {
        // Another thread inserted first; keep the existing one to preserve
        // sharing and discard the duplicate.
        LOG_INFO("net") << "TLS context race resolved for cert=" << cert_path
                        << " key=" << key_path;
        return it->second;
    }
    cache_[key] = ctx;
    LOG_INFO("net") << "TLS context created for cert=" << cert_path
                    << " key=" << key_path;
    return ctx;
}

bool TlsContextManager::empty() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return cache_.empty();
}

}  // namespace galaxy::core::net
