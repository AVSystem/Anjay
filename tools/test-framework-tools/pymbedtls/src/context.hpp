/*
 * Copyright 2017-2026 AVSystem <avsystem@avsystem.com>
 * AVSystem Anjay LwM2M SDK
 * All rights reserved.
 *
 * Licensed under AVSystem Anjay LwM2M Client SDK - Non-Commercial License.
 * See the attached LICENSE file for details.
 */

#ifndef PYMBEDTLS_CONTEXT_HPP
#define PYMBEDTLS_CONTEXT_HPP

#include <memory>
#include <string>

#include <mbedtls/ssl_cache.h>

namespace ssl {

class SecurityInfo;

class Context {
    mbedtls_ssl_cache_context session_cache_;
    std::shared_ptr<SecurityInfo> security_;
    bool debug_;
    bool server_support_cid_;
    std::string connection_id_;

public:
    Context(std::shared_ptr<SecurityInfo> security,
            bool debug,
            std::string connection_id,
            bool server_support_cid);
    ~Context();

    mbedtls_ssl_cache_context *session_cache() {
        return &session_cache_;
    }

    std::shared_ptr<SecurityInfo> security() const {
        return security_;
    }

    std::string connection_id() const {
        return connection_id_;
    }

    bool debug() const {
        return debug_;
    }

    bool server_support_cid() const {
        return server_support_cid_;
    }
};

} // namespace ssl

#endif // PYMBEDTLS_CONTEXT_HPP
