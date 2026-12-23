// SPDX-License-Identifier: AGPL-3.0-only
// pchat.net.transport -- Native Windows WinHTTP TLS 1.2/1.3 & streaming
// HTTP/1.1/2 transport overlay.
module;
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <winhttp.h>

export module pchat.net.transport;

import std;
import pchat.core.types;
import pchat.net.url;
import pchat.net.proxy;
import pchat.net.http;

namespace {

std::wstring utf8_to_wide(std::string_view s) {
  if (s.empty())
    return {};
  const int needed = ::MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()),
                                           nullptr, 0);
  if (needed <= 0)
    return {};
  std::wstring out(static_cast<std::size_t>(needed), L'\0');
  (void)::MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), needed);
  return out;
}

std::string wide_to_utf8(std::wstring_view s) {
  if (s.empty())
    return {};
  const int needed = ::WideCharToMultiByte(CP_UTF8, 0, s.data(), static_cast<int>(s.size()),
                                           nullptr, 0, nullptr, nullptr);
  if (needed <= 0)
    return {};
  std::string out(static_cast<std::size_t>(needed), '\0');
  (void)::WideCharToMultiByte(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), needed,
                              nullptr, nullptr);
  return out;
}

struct winhttp_handle {
  HINTERNET h = nullptr;
  ~winhttp_handle() {
    if (h)
      ::WinHttpCloseHandle(h);
  }
  winhttp_handle() = default;
  explicit winhttp_handle(HINTERNET ptr) : h(ptr) {}
  winhttp_handle(const winhttp_handle &) = delete;
  winhttp_handle &operator=(const winhttp_handle &) = delete;
};

pchat::net::http_response run_winhttp(const pchat::net::http_request &req,
                                      pchat::net::http_stream_sink *sink,
                                      const pchat::net::proxy_config &proxy) {
  using namespace pchat::net;
  http_response resp;
  const parsed_url u = parse_url(req.url);
  if (!u.valid || (u.scheme != "http" && u.scheme != "https")) {
    resp.error = "invalid HTTP/HTTPS URL";
    return resp;
  }

  DWORD access_type = WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY;
  std::wstring proxy_str;
  if (proxy.kind == pchat::core::transport_proxy_kind::http && !proxy.proxy_host.empty() &&
      proxy.proxy_port > 0) {
    access_type = WINHTTP_ACCESS_TYPE_NAMED_PROXY;
    proxy_str = utf8_to_wide(proxy.proxy_host + ":" + std::to_string(proxy.proxy_port));
  }

  winhttp_handle session(::WinHttpOpen(L"ProgressiveChat/0.1", access_type,
                                       proxy_str.empty() ? WINHTTP_NO_PROXY_NAME : proxy_str.c_str(),
                                       WINHTTP_NO_PROXY_BYPASS, 0));
  if (!session.h) {
    resp.error = "WinHttpOpen failed";
    return resp;
  }
  (void)::WinHttpSetTimeouts(session.h, req.timeout_ms, req.timeout_ms, req.timeout_ms,
                             req.timeout_ms);

  const std::wstring whost = utf8_to_wide(u.host);
  winhttp_handle conn(::WinHttpConnect(session.h, whost.c_str(),
                                       static_cast<INTERNET_PORT>(u.effective_port()), 0));
  if (!conn.h) {
    resp.error = "WinHttpConnect failed";
    return resp;
  }

  const std::wstring wmethod = utf8_to_wide(req.method);
  const std::wstring wtarget = utf8_to_wide(u.request_target());
  const DWORD flags = (u.scheme == "https") ? WINHTTP_FLAG_SECURE : 0u;
  winhttp_handle hreq(::WinHttpOpenRequest(conn.h, wmethod.c_str(), wtarget.c_str(), nullptr,
                                           WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags));
  if (!hreq.h) {
    resp.error = "WinHttpOpenRequest failed";
    return resp;
  }

  std::string hdr_block;
  for (const auto &[k, v] : req.headers)
    hdr_block += k + ": " + v + "\r\n";
  const std::wstring whdrs = utf8_to_wide(hdr_block);

  LPVOID body_ptr =
      req.body.empty() ? WINHTTP_NO_REQUEST_DATA : const_cast<char *>(req.body.data());
  const DWORD body_len = static_cast<DWORD>(req.body.size());
  if (!::WinHttpSendRequest(hreq.h, whdrs.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS : whdrs.c_str(),
                            whdrs.empty() ? 0u : static_cast<DWORD>(whdrs.size()), body_ptr,
                            body_len, body_len, 0)) {
    resp.error = "WinHttpSendRequest failed";
    return resp;
  }
  if (!::WinHttpReceiveResponse(hreq.h, nullptr)) {
    resp.error = "WinHttpReceiveResponse failed";
    return resp;
  }

  DWORD status_code = 0;
  DWORD status_sz = sizeof(status_code);
  if (::WinHttpQueryHeaders(hreq.h, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                            WINHTTP_HEADER_NAME_BY_INDEX, &status_code, &status_sz,
                            WINHTTP_NO_HEADER_INDEX)) {
    resp.status = static_cast<int>(status_code);
  }

  DWORD raw_hdr_sz = 0;
  (void)::WinHttpQueryHeaders(hreq.h, WINHTTP_QUERY_RAW_HEADERS_CRLF, WINHTTP_HEADER_NAME_BY_INDEX,
                              WINHTTP_NO_OUTPUT_BUFFER, &raw_hdr_sz, WINHTTP_NO_HEADER_INDEX);
  if (raw_hdr_sz > 0) {
    std::wstring raw_whdrs(raw_hdr_sz / sizeof(wchar_t), L'\0');
    if (::WinHttpQueryHeaders(hreq.h, WINHTTP_QUERY_RAW_HEADERS_CRLF, WINHTTP_HEADER_NAME_BY_INDEX,
                              raw_whdrs.data(), &raw_hdr_sz, WINHTTP_NO_HEADER_INDEX)) {
      const std::string raw_utf8 = wide_to_utf8(raw_whdrs);
      std::size_t pos = 0;
      while (pos < raw_utf8.size()) {
        const std::size_t nl = raw_utf8.find("\r\n", pos);
        const std::string_view line =
            nl == std::string::npos ? std::string_view(raw_utf8).substr(pos)
                                    : std::string_view(raw_utf8).substr(pos, nl - pos);
        pos = nl == std::string::npos ? raw_utf8.size() : nl + 2;
        if (const std::size_t colon = line.find(':'); colon != std::string_view::npos) {
          resp.headers_lower.insert_or_assign(ascii_lower(trim_ws(line.substr(0, colon))),
                                              trim_ws(line.substr(colon + 1)));
        }
      }
    }
  }

  if (sink && !sink->on_headers(resp.status, resp.headers_lower))
    return resp;

  char buf[4096];
  for (;;) {
    DWORD avail = 0;
    if (!::WinHttpQueryDataAvailable(hreq.h, &avail) || avail == 0)
      break;
    const DWORD to_read = std::min<DWORD>(avail, static_cast<DWORD>(sizeof(buf)));
    DWORD got = 0;
    if (!::WinHttpReadData(hreq.h, buf, to_read, &got) || got == 0)
      break;
    if (sink) {
      if (!sink->on_body_chunk(std::string_view(buf, got)))
        break;
    } else {
      resp.body.append(buf, got);
    }
  }
  return resp;
}

}  // namespace

export namespace pchat::net {

[[nodiscard]] bool tls_supported() noexcept { return true; }

[[nodiscard]] http_response perform_http(const http_request &req,
                                         const proxy_config &proxy = {},
                                         std::string_view = {}) {
  return run_winhttp(req, nullptr, proxy);
}

[[nodiscard]] http_response perform_http_stream(const http_request &req, http_stream_sink &sink,
                                                const proxy_config &proxy = {},
                                                std::string_view = {}) {
  return run_winhttp(req, &sink, proxy);
}

}  // namespace pchat::net
