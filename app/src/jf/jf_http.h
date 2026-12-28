/*
 * Jelly5 — Jellyfin for PS5
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * One blocking HTTP request using shared libcurl implementation on console
 * and host. HTTPS verifies certificate and hostname; redirects are refused.
 * See docs/TRANSPORT_SECURITY.md for CA provisioning.
 */
#pragma once

#include <string>
#include <vector>

namespace jf {

enum class TransportFailure { None, Initialization, Configuration, Connection, Timeout, CaBundle, Untrusted, Tls, Redirect, Other };

struct HttpResponse {
    int status = 0;          /* HTTP status; 0 when no response arrived */
    std::string body;
    std::string error;       /* transport error text, if any */
    std::vector<std::string> cookies;   /* Set-Cookie values received ("name=value; Path=/ ...") */
    TransportFailure failure = TransportFailure::None;
    bool ok() const { return status >= 200 && status < 300; }
};

/* What http_request makes of the server's status: any 2xx is 200, a redirect is
 * refused, 5xx is 500, and a 4xx other than 400, 401, 403 and 404 is 499 (429 too).
 * Every status from 400 up also sets error, with failure left at None. */
inline void narrow_status(HttpResponse &res)
{
    if (res.status >= 200 && res.status < 300) {
        res.status = 200;
    } else {
        if (res.status >= 300 && res.status < 400) {
            res.failure = TransportFailure::Redirect;
            res.error = "HTTP redirect refused";
        } else if (res.status >= 400) {
            if (res.status >= 500) res.status = 500;
            else if (res.status != 400 && res.status != 401 && res.status != 403 && res.status != 404)
                res.status = 499;
            res.error = "HTTP error " + std::to_string(res.status);
        }
        res.body.clear();
        res.cookies.clear();
    }
}

/* headers: "Name: value" lines without line endings. A non-empty body is
 * sent as application/json. */
HttpResponse http_request(const std::string &method, const std::string &url,
                          const std::vector<std::string> &headers, const std::string &body,
                          int timeout_s);

} // namespace jf
