// update_net.h -- update1: the update check's one HTTPS request (update.h), with what the system already has and no
// library in the package:
//   Windows: WinHTTP (winhttp.dll; the system's proxy settings, its certificate store)
//   Linux:   libcurl, loaded at run time (libcurl.so.4, else libcurl-gnutls.so.4); without it the check says it
//            cannot check
//   macOS:   the system's libcurl (/usr/lib/libcurl.4.dylib), loaded the same way
// TLS certificates and host names are verified; redirects are followed on HTTPS only; proxies as the system library
// does by default (WinHTTP's automatic settings, libcurl's https_proxy / all_proxy). Not used by any test or
// --screenshot check (they feed canned answers through update.h's response_from_file_text).
#ifndef B3LAUNCHER_UPDATE_NET_H
#define B3LAUNCHER_UPDATE_NET_H

#include "update.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>

namespace b3launcher::update {

// GET `url` (https only) with this User-Agent and `Accept: application/vnd.github+json`; `timeout_ms` bounds the
// connection and the whole answer; a body over `max_bytes` fails. Blocks: run it on a thread of its own.
// 1.1: `download` asks for a file (a release asset: Accept: application/octet-stream, no API version header) instead of
// the API's JSON. robust2: the connection (name lookup, connect, TLS) is bounded by min(`timeout_ms`, 15 s); `cancel`
// (when set, checked while the answer comes, at least once a second) stops the request: !ok, error "cancelled".
// getmods: `follow` false leaves a redirect to the caller: the 3xx answer comes back with its target in
// Response::location (the GET MODS page checks each address's host before it asks it).
Response https_get(const std::string& url, const std::string& user_agent, int timeout_ms = 8000, std::size_t max_bytes = std::size_t(1) << 20,
                   bool download = false, const std::atomic<bool>* cancel = nullptr, bool follow = true);

// hdpackdl: a large download written as it comes, never held in memory (the HD Textures page's pack, hdpack.h).
// `from` > 0 asks for the rest from that byte on (Range: bytes=<from>-). The body of a 200 or 206 answer goes to
// `write` piece by piece with the status (false from it stops the request: !ok, error "could not write the file");
// another answer's body is dropped (its first 64 KB at most). Redirects are never followed: a 3xx comes back with its
// target in Response::location (the caller checks each host, getmods::get_checked). No limit on the whole transfer:
// the connection within 15 s, then no byte for 60 s stops it. `cancel` as https_get. `loopback_http`: an
// http://127.0.0.1 or http://localhost address is also asked (the launcher's --hdpack-check against a local server;
// never the page's download); otherwise https only.
using StreamWrite = std::function<bool(int status, const char* data, std::size_t len)>;
Response https_stream(const std::string& url, const std::string& user_agent, std::uint64_t from, const StreamWrite& write,
                      const std::atomic<bool>* cancel = nullptr, bool loopback_http = false);
// "http://127.0.0.1[:port]/..." or "http://localhost[:port]/..."
bool loopback_http_url(const std::string& url);

}  // namespace b3launcher::update

#endif
