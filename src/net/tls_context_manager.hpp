// net/tls_context_manager.hpp
//
// TLS context management (section 4.4 of server_design.md).
//
// Section 4.4: "TCP and WebSocket each listen on independent ports, and each
// can independently configure enable/disable and TLS certificates. The same
// certificate shares a single boost::asio::ssl::context."
//
// This manager loads certificate/private-key pairs from disk, constructs a
// server-side boost::asio::ssl::context (TLSv1.2 minimum, legacy protocols
// disabled), and deduplicates by the (cert_path, key_path) pair so that TCP
// and WebSocket listeners configured with the same certificate share one
// ssl::context instance.
//
// Thread-safe: get_or_create may be called concurrently from multiple listener
// setup paths. Intended to be called during startup before I/O begins.
#pragma once

#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>

#include <boost/asio/ssl/context.hpp>

#include "galaxy_export.h"

namespace galaxy::core::net {

class GALAXY_API TlsContextManager {
public:
    TlsContextManager() = default;
    ~TlsContextManager() = default;

    TlsContextManager(const TlsContextManager&) = delete;
    TlsContextManager& operator=(const TlsContextManager&) = delete;

    // Load the certificate and private key from the given file paths, create a
    // server-side ssl::context (TLSv1.2 minimum), and return a shared handle.
    // If the same (cert_path, key_path) pair was loaded before, returns the
    // existing shared context (section 4.4: same cert shares one context).
    // Throws std::runtime_error on file-not-found, read error, or any OpenSSL
    // error during context initialization.
    std::shared_ptr<boost::asio::ssl::context> get_or_create(
        const std::string& cert_path, const std::string& key_path);

    // Whether no TLS context has been created yet.
    bool empty() const;

private:
    struct Key {
        std::string cert_path;
        std::string key_path;
        bool operator==(const Key& other) const noexcept {
            return cert_path == other.cert_path
                && key_path == other.key_path;
        }
    };
    struct KeyHash {
        std::size_t operator()(const Key& k) const noexcept {
            std::hash<std::string> h;
            return h(k.cert_path) ^ (h(k.key_path) << 1U);
        }
    };

    mutable std::mutex mutex_;
    std::unordered_map<Key, std::shared_ptr<boost::asio::ssl::context>,
                       KeyHash> cache_;
};

}  // namespace galaxy::core::net
