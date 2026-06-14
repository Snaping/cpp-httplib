#!/usr/bin/env python3
"""TRANSITIONAL, manifest-driven carve of the single-header httplib.h into the
modular tree under include/httplib/ + (later) src/.

WHY THIS EXISTS (and why it is temporary):
  The canonical source during the refactor is the immutable single header
  `httplib.h`. Hand-moving 20k lines across ~25 files would be error-prone, so
  instead we describe each module as a set of *original* line ranges in a
  MANIFEST and regenerate the entire tree deterministically on every run. The
  monolith file is never edited, so every run is reproducible and reversible.

  Layout (decided): the modular declaration headers under include/httplib/ are
  the source of truth for the public API; all out-of-line definitions compile
  as ONE unit, src/httplib.cc, into the httplib::httplib library. A few
  self-contained modules (stream/sse/result) are peeled into their own
  src/*.cc via per-module impl_ranges. Single-header distribution is produced
  by scripts/amalgamate.py.

USAGE (from repo root):  python scripts/carve.py
"""
import os

SRC = "httplib.h"
OUT_ROOT = "include"
SRC_ROOT = "src"

# The single-header layout (verified by inspection):
#   L1-7     file comment
#   L8-9     outer include guard CPPHTTPLIB_HTTPLIB_H   -> umbrella
#   L11-510  version + config macros + platform #includes -> core/config.h
#   L511-513 "* Declaration" banner
#   L514     namespace httplib {   (declaration region runs to ~L3926)
#   L3927    border ; L3928-20608 implementation region ; L20609 border
#   L20611   } // namespace httplib
#   L20613   #endif // CPPHTTPLIB_HTTPLIB_H              -> umbrella
BODY_RANGE = (511, 20611)  # everything that lives inside (or around) namespace httplib

# --- MANIFEST ---------------------------------------------------------------
# Each module: path (under include/), include guard, whether to wrap its sliced
# content in `namespace httplib { ... }`, system #includes, intra-tree deps, and
# the list of (start,end) inclusive ORIGINAL line ranges to extract.
# Order matters: it is also the umbrella include order (dependency order).
MODULES = [
    {
        "path": "httplib/core/config.h",
        "guard": "CPPHTTPLIB_CORE_CONFIG_H",
        "namespace": False,
        "sys_includes": [],
        "deps": [],
        "ranges": [(11, 510)],
    },
    {
        "path": "httplib/core/types.h",
        "guard": "CPPHTTPLIB_CORE_TYPES_H",
        "namespace": True,
        "sys_includes": [],
        "deps": ["httplib/core/config.h"],
        # ws::WebSocket fwd; detail utils (make_unique/case_ignore/scope_exit/
        # from_chars/parse_port/UrlComponents+parse_url); SSLVerifierResponse/
        # SystemCAMode/StatusCode enums; Headers/Params/Match/Progress aliases;
        # detail::any_storage; UserData; Response fwd + ResponseHandler.
        # Fully header-only (inline/templates/structs) -> no .cc counterpart.
        "ranges": [(516, 989)],
    },
    {
        "path": "httplib/core/content.h",
        "guard": "CPPHTTPLIB_CORE_CONTENT_H",
        "namespace": True,
        "sys_includes": [],
        "deps": ["httplib/core/config.h", "httplib/core/types.h"],
        # FormData/FormField/MultipartFormData/UploadFormData; DataSink;
        # ContentProvider/ContentReceiver aliases; FormDataProvider +
        # make_file_provider/make_file_body; ContentReader; Range/Ranges.
        # MultipartFormData accessor defs live out-of-line (stay in _monolith).
        "ranges": [(991, 1170)],
        # DEFERRED peel: MultipartFormData::get_file uses detail::get_multimap_value,
        # not yet header-declared (defined in impl region).
    },
    {
        "path": "httplib/ssl/ssl_types.h",
        "guard": "CPPHTTPLIB_SSL_TYPES_H",
        "namespace": True,
        "sys_includes": [],
        "deps": ["httplib/core/config.h"],
        # SSL-guarded tls:: public type layer: opaque handle aliases, Version/
        # SanType/SanEntry/VerifyContext/ErrorCode/TlsError/PeerCert. The whole
        # block (incl. #ifdef..#endif) is carved as a unit; defs stay in monolith.
        "ranges": [(1172, 1269)],
    },
    {
        "path": "httplib/core/request.h",
        "guard": "CPPHTTPLIB_CORE_REQUEST_H",
        "namespace": True,
        "sys_includes": [],
        "deps": ["httplib/core/config.h", "httplib/core/types.h",
                 "httplib/core/content.h", "httplib/ssl/ssl_types.h"],
        # struct Request: server+client fields, header/param accessor decls,
        # SSL-guarded ssl/peer_cert()/sni() members. Defs stay in _monolith.
        "ranges": [(1271, 1336)],
        # DEFERRED peel: Request defs call detail::get_multimap_value /
        # extract_media_type, not yet header-declared (defined in impl region).
    },
    {
        "path": "httplib/core/response.h",
        "guard": "CPPHTTPLIB_CORE_RESPONSE_H",
        "namespace": True,
        "sys_includes": [],
        "deps": ["httplib/core/config.h", "httplib/core/types.h",
                 "httplib/core/content.h"],
        # struct Response: status/headers/body, set_content/redirect/provider
        # decls, inline dtor. Defs stay in _monolith.
        "ranges": [(1337, 1403)],
        # DEFERRED peel: Response defs use detail::get_header_value_count /
        # set_header / get_multimap_value / ContentProviderAdapter, not yet
        # header-declared (defined in impl region).
    },
    {
        "path": "httplib/core/stream.h",
        "guard": "CPPHTTPLIB_CORE_STREAM_H",
        "namespace": True,
        "sys_includes": [],
        "deps": ["httplib/core/config.h"],
        # enum class Error (+ to_string/operator<< decls) and the abstract Stream
        # interface. Stream::get_error() uses Error, so they ship together.
        "ranges": [(1404, 1477)],
    },
    {
        "path": "httplib/core/threadpool.h",
        "guard": "CPPHTTPLIB_CORE_THREADPOOL_H",
        "namespace": True,
        "sys_includes": [
            "<condition_variable>", "<functional>", "<list>",
            "<mutex>", "<thread>", "<vector>",
        ],
        "deps": ["httplib/core/config.h"],
        "ranges": [(1479, 1519)],  # class TaskQueue + class ThreadPool
    },
    {
        "path": "httplib/core/common.h",
        "guard": "CPPHTTPLIB_CORE_COMMON_H",
        "namespace": True,
        "sys_includes": [],
        "deps": ["httplib/core/config.h", "httplib/core/types.h",
                 "httplib/core/request.h", "httplib/core/response.h",
                 "httplib/core/stream.h"],
        # Cross-cutting aliases (Logger/ErrorLogger/SocketOptions) and free
        # function decls (default_socket_options/set_socket_opt/status_message/
        # to_string(Error)/operator<</get_bearer_token_auth). Defs in _monolith.
        "ranges": [(1521, 1539)],
    },
    {
        "path": "httplib/detail/internal.h",
        "guard": "CPPHTTPLIB_DETAIL_INTERNAL_H",
        "namespace": True,
        "sys_includes": [],
        "deps": ["httplib/core/config.h", "httplib/core/types.h",
                 "httplib/core/content.h", "httplib/core/request.h",
                 "httplib/core/stream.h"],
        # namespace detail: routing matchers (MatcherBase/PathParamsMatcher/
        # RegexMatcher) plus internal helper decls (close_socket/write_headers/
        # set_socket_opt_time/multipart content-length+provider). Defs in monolith.
        "ranges": [(1541, 1629)],
    },
    {
        "path": "httplib/server/http_server.h",
        "guard": "CPPHTTPLIB_SERVER_HTTP_SERVER_H",
        "namespace": True,
        "sys_includes": [],
        "deps": ["httplib/core/config.h", "httplib/core/types.h",
                 "httplib/core/content.h", "httplib/core/request.h",
                 "httplib/core/response.h", "httplib/core/stream.h",
                 "httplib/core/threadpool.h", "httplib/core/common.h",
                 "httplib/detail/internal.h"],
        # class Server: routing/handler registration, mount points, timeouts,
        # listen/bind, WebSocket hooks. Member-function defs stay in _monolith.
        "ranges": [(1631, 1911)],
    },
    {
        "path": "httplib/core/result.h",
        "guard": "CPPHTTPLIB_CORE_RESULT_H",
        "namespace": True,
        "sys_includes": [],
        "deps": ["httplib/core/config.h", "httplib/core/types.h",
                 "httplib/core/response.h", "httplib/core/stream.h"],
        # class Result: owns Response + Error + request headers; SSL-guarded
        # ssl_error()/ssl_backend_error() accessors. Accessor defs in _monolith.
        "ranges": [(1913, 1967)],
        # Result request-header accessor defs. (SSL ssl_error()/ssl_backend_error()
        # accessors stay in monolith: guarded, unverifiable without OpenSSL here.)
        "impl_ranges": [(10051, 10071)],
    },
    {
        "path": "httplib/client/client_connection.h",
        "guard": "CPPHTTPLIB_CLIENT_CLIENT_CONNECTION_H",
        "namespace": True,
        "sys_includes": [],
        "deps": ["httplib/core/config.h", "httplib/ssl/ssl_types.h"],
        # struct ClientConnection: socket + (SSL-guarded) tls::session_t handle,
        # move-only. Self-contained #ifdef blocks. ~ClientConnection in monolith.
        "ranges": [(1969, 2009)],
    },
    {
        "path": "httplib/detail/client.h",
        "guard": "CPPHTTPLIB_DETAIL_CLIENT_H",
        "namespace": True,
        "sys_includes": [],
        "deps": ["httplib/core/config.h", "httplib/core/types.h",
                 "httplib/core/stream.h"],
        # namespace detail client-side helpers: ChunkedDecoder/decompressor fwd,
        # BodyReader, NoProxyKind/NoProxyEntry/NormalizedTarget, IPBytes. The
        # fwd-decls here let ClientImpl's declaration avoid pulling later types.
        "ranges": [(2011, 2063)],
    },
    {
        "path": "httplib/client/client_impl.h",
        "guard": "CPPHTTPLIB_CLIENT_CLIENT_IMPL_H",
        "namespace": True,
        "sys_includes": [],
        "deps": ["httplib/core/config.h", "httplib/core/types.h",
                 "httplib/core/content.h", "httplib/core/request.h",
                 "httplib/core/response.h", "httplib/core/stream.h",
                 "httplib/core/common.h", "httplib/core/result.h",
                 "httplib/ssl/ssl_types.h",
                 "httplib/client/client_connection.h",
                 "httplib/detail/client.h", "httplib/detail/internal.h"],
        # class ClientImpl: the HTTP client engine (request send, redirects,
        # proxy, timeouts) incl. nested Socket/StreamHandle and SSL-guarded
        # members. All member-function defs stay in _monolith.
        "ranges": [(2065, 2475)],
    },
    {
        "path": "httplib/client/http_client.h",
        "guard": "CPPHTTPLIB_CLIENT_HTTP_CLIENT_H",
        "namespace": True,
        "sys_includes": [],
        "deps": ["httplib/core/config.h", "httplib/core/types.h",
                 "httplib/core/content.h", "httplib/core/request.h",
                 "httplib/core/response.h", "httplib/core/stream.h",
                 "httplib/core/common.h", "httplib/core/result.h",
                 "httplib/ssl/ssl_types.h", "httplib/client/client_impl.h"],
        # class Client: public facade owning a unique_ptr<ClientImpl>; verb
        # methods (Get/Post/Put/...) return Result; returns ClientImpl::
        # StreamHandle so needs ClientImpl complete. Defs in _monolith.
        "ranges": [(2477, 2698)],
    },
    {
        "path": "httplib/ssl/ssl_manager.h",
        "guard": "CPPHTTPLIB_SSL_SSL_MANAGER_H",
        "namespace": True,
        "sys_includes": [],
        "deps": ["httplib/core/config.h", "httplib/core/types.h",
                 "httplib/core/response.h", "httplib/core/stream.h",
                 "httplib/ssl/ssl_types.h", "httplib/server/http_server.h",
                 "httplib/client/client_impl.h"],
        # SSL-guarded SSLServer (: Server) and SSLClient (: ClientImpl). Entire
        # block lives under one #ifdef CPPHTTPLIB_SSL_ENABLED. Defs in monolith.
        "ranges": [(2700, 2837)],
    },
    {
        "path": "httplib/core/timeouts.h",
        "guard": "CPPHTTPLIB_CORE_TIMEOUTS_H",
        "namespace": True,
        "sys_includes": [],
        "deps": ["httplib/core/config.h", "httplib/core/types.h",
                 "httplib/server/http_server.h", "httplib/client/client_impl.h",
                 "httplib/client/http_client.h"],
        # namespace detail: duration_to_sec_and_usec/str_len/is_numeric/
        # get_header_value_u64; plus httplib-level inline template timeout setters
        # for Server/ClientImpl/Client. All inline/templates -> stay in header.
        "ranges": [(2839, 2966)],
    },
    {
        "path": "httplib/core/utility.h",
        "guard": "CPPHTTPLIB_CORE_UTILITY_H",
        "namespace": True,
        "sys_includes": [],
        "deps": ["httplib/core/config.h", "httplib/core/types.h",
                 "httplib/core/content.h"],
        # Public free-function decls: hosted_at; JS-style + RFC3986 uri encode/
        # decode; sanitize_filename; append_query_params; make_range_header;
        # make_basic_authentication_header. Defs stay in _monolith.
        "ranges": [(2968, 3001)],
    },
    {
        "path": "httplib/detail/helpers.h",
        "guard": "CPPHTTPLIB_DETAIL_HELPERS_H",
        "namespace": True,
        "sys_includes": [],
        "deps": ["httplib/core/config.h", "httplib/core/types.h",
                 "httplib/core/content.h", "httplib/core/request.h",
                 "httplib/core/response.h", "httplib/core/stream.h",
                 "httplib/core/common.h"],
        # One cohesive namespace detail block: u8string_to_wstring(Win), FileStat,
        # socket/divide/split/parse free-fn decls, EncodingType, BufferStream,
        # compressor/decompressor family (zlib/brotli/zstd guarded),
        # stream_line_reader, ChunkedDecoder, mmap, nested namespace fields.
        # Carved as a unit (preserves its inner namespace detail{}). Defs in
        # _monolith. NOTE: transitional grouping; may be re-split topically when
        # the modules are frozen.
        "ranges": [(3002, 3317)],
    },
    {
        "path": "httplib/ssl/ssl_impl_types.h",
        "guard": "CPPHTTPLIB_SSL_SSL_IMPL_TYPES_H",
        "namespace": True,
        "sys_includes": [],
        "deps": ["httplib/core/config.h", "httplib/ssl/ssl_types.h"],
        # SSL-guarded tls::impl backend context structs (MbedTlsContext under
        # CPPHTTPLIB_MBEDTLS_SUPPORT; WolfSSLContext/WolfSSLCAStore under
        # CPPHTTPLIB_WOLFSSL_SUPPORT). Backend headers come via config.h. The
        # whole block is inside #ifdef CPPHTTPLIB_SSL_ENABLED. Defs in monolith.
        "ranges": [(3319, 3384)],
    },
    {
        "path": "httplib/client/stream_api.h",
        "guard": "CPPHTTPLIB_CLIENT_STREAM_API_H",
        "namespace": True,
        "sys_includes": [],
        "deps": ["httplib/core/config.h", "httplib/core/types.h",
                 "httplib/core/content.h", "httplib/client/client_impl.h"],
        # namespace stream: class Result (owns ClientImpl::StreamHandle; decl
        # only, defs in monolith) + inline Get/Post/Put/Patch/Delete/Head/Options
        # function templates over ClientType. Templates -> stay in header.
        "ranges": [(3386, 3669)],
        # stream::Result out-of-line member definitions (impl region).
        "impl_ranges": [(3933, 4014)],
    },
    {
        "path": "httplib/sse/sse.h",
        "guard": "CPPHTTPLIB_SSE_SSE_H",
        "namespace": True,
        "sys_includes": [],
        "deps": ["httplib/core/config.h", "httplib/core/types.h",
                 "httplib/core/stream.h", "httplib/client/http_client.h"],
        # namespace sse: struct SSEMessage + class SSEClient (holds Client&;
        # event handlers, auto-reconnect, blocking + async start). Decls only.
        "ranges": [(3671, 3751)],
        # SSEClient out-of-line member definitions (whole namespace sse block).
        "impl_ranges": [(4016, 4279)],
    },
    {
        "path": "httplib/ws/websocket.h",
        "guard": "CPPHTTPLIB_WS_WEBSOCKET_H",
        "namespace": True,
        "sys_includes": [],
        "deps": ["httplib/core/config.h", "httplib/core/types.h",
                 "httplib/core/request.h", "httplib/core/stream.h",
                 "httplib/core/common.h", "httplib/ssl/ssl_types.h",
                 "httplib/server/http_server.h"],
        # namespace ws: Opcode/CloseStatus/ReadResult enums; class WebSocket
        # (inline private ctors w/ heartbeat; friend httplib::Server); class
        # WebSocketClient (SSL-guarded members); nested namespace ws::impl
        # (is_valid_utf8/read_websocket_frame decls). Decls only.
        "ranges": [(3753, 3925)],
        # DEFERRED peel: ws impl calls detail::SocketStream / write_websocket_frame
        # / shutdown_socket / perform_websocket_handshake, whose declarations still
        # live in the impl region (not in any header). Surface those into a detail
        # header before assigning impl_ranges here, else ws.cc won't compile alone.
    },
]
# ---------------------------------------------------------------------------


def read_lines(path):
    with open(path, "r", encoding="utf-8", newline="") as f:
        return f.readlines()


def write_file(path, text):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w", encoding="utf-8", newline="") as f:
        f.write(text)
    print(f"  wrote {path}  ({text.count(chr(10))} lines)")


def sl(lines, start, end):
    return "".join(lines[start - 1:end])


def main():
    if not os.path.exists(SRC):
        raise SystemExit(f"error: {SRC} not found; run from repo root")
    lines = read_lines(SRC)
    n = len(lines)
    print(f"source {SRC}: {n} lines")

    def expect(idx, needle):
        got = lines[idx - 1].rstrip("\n")
        if needle not in got:
            raise SystemExit(f"anchor L{idx}: expected {needle!r}, got {got!r}")

    expect(8, "#ifndef CPPHTTPLIB_HTTPLIB_H")
    expect(11, 'CPPHTTPLIB_VERSION "')
    expect(514, "namespace httplib {")
    expect(20611, "} // namespace httplib")
    expect(20613, "#endif // CPPHTTPLIB_HTTPLIB_H")

    # Validate ranges: in-bounds and non-overlapping.
    claimed = {}  # line number -> module path
    for m in MODULES:
        for (a, b) in m["ranges"]:
            if not (1 <= a <= b <= n):
                raise SystemExit(f"{m['path']}: bad range ({a},{b})")
            for ln in range(a, b + 1):
                if ln in claimed:
                    raise SystemExit(
                        f"overlap at L{ln}: {m['path']} vs {claimed[ln]}"
                    )
                claimed[ln] = m["path"]

    # Emit module headers.
    print("writing module headers:")
    for m in MODULES:
        parts = [f"#ifndef {m['guard']}\n#define {m['guard']}\n\n"]
        for inc in m["sys_includes"]:
            parts.append(f"#include {inc}\n")
        if m["sys_includes"]:
            parts.append("\n")
        for dep in m["deps"]:
            parts.append(f'#include "{dep}"\n')
        if m["deps"]:
            parts.append("\n")
        body = "".join(sl(lines, a, b) for (a, b) in m["ranges"])
        if m["namespace"]:
            parts.append("namespace httplib {\n\n")
            parts.append(body)
            parts.append("\n} // namespace httplib\n")
        else:
            parts.append(body)
        parts.append(f"\n#endif // {m['guard']}\n")
        write_file(os.path.join(OUT_ROOT, m["path"]), "".join(parts))

    # --- Implementation region -> src/*.cc (mirrors split.py) ---------------
    # Everything strictly inside the BORDER-delimited region is out-of-line
    # definition that is safe to move into a .cc with `inline ` stripped. The
    # monolith is arranged so templates / inline free functions / udl stay
    # OUTSIDE this region (i.e. in the declaration layer carved above), so a
    # blunt `inline ` strip on the impl region is exactly what split.py does.
    def is_border(line):
        s = line.rstrip("\r\n")  # tolerate CRLF: the monolith uses \r\n endings
        return s.startswith("// -") and set(s[3:]) == {"-"}

    impl_line_nums = []
    in_impl = False
    for i in range(1, n + 1):
        if is_border(lines[i - 1]):
            in_impl = not in_impl
        elif in_impl:
            impl_line_nums.append(i)
    impl_set = set(impl_line_nums)
    if in_impl:
        raise SystemExit("unbalanced BORDER lines: implementation region not closed")

    # Validate per-module impl_ranges (optional): subset of the impl region and
    # non-overlapping. Modules without impl_ranges contribute no .cc of their own.
    impl_claimed = {}  # line number -> module path
    for m in MODULES:
        for (a, b) in m.get("impl_ranges", []):
            if not (1 <= a <= b <= n):
                raise SystemExit(f"{m['path']}: bad impl range ({a},{b})")
            for ln in range(a, b + 1):
                if ln not in impl_set:
                    raise SystemExit(
                        f"{m['path']}: impl L{ln} is not in the implementation region")
                if ln in impl_claimed:
                    raise SystemExit(
                        f"impl overlap at L{ln}: {m['path']} vs {impl_claimed[ln]}")
                impl_claimed[ln] = m["path"]

    def strip_inline(text):
        return text.replace("inline ", "")

    def cc_rel(header_path):
        # "httplib/core/foo.h" -> "core/foo.cc"
        rel = header_path[len("httplib/"):] \
            if header_path.startswith("httplib/") else header_path
        return (rel[:-2] if rel.endswith(".h") else rel) + ".cc"

    def cc_text(body):
        return ('#include "httplib.h"\n\nnamespace httplib {\n\n'
                + body + "\n} // namespace httplib\n")

    print("writing implementation units:")
    for m in MODULES:
        rngs = m.get("impl_ranges", [])
        if not rngs:
            continue
        body = strip_inline("".join(sl(lines, a, b) for (a, b) in rngs))
        write_file(os.path.join(SRC_ROOT, cc_rel(m["path"])), cc_text(body))

    # Main implementation unit: impl region minus everything peeled into a
    # per-module .cc above.
    residual = strip_inline(
        "".join(lines[ln - 1] for ln in impl_line_nums if ln not in impl_claimed))
    impl_cc = (
        "// Canonical out-of-line implementation unit for httplib, compiled into\n"
        "// the httplib::httplib library. Holds every definition from the original\n"
        "// single header's implementation region except the self-contained modules\n"
        "// peeled into their own src/*.cc (see MODULES impl_ranges).\n"
        + cc_text(residual)
    )
    write_file(os.path.join(SRC_ROOT, "httplib.cc"), impl_cc)

    # Emit umbrella (declaration headers only; implementations live in src/*.cc).
    inc_lines = "".join(f'#include "{m["path"]}"\n' for m in MODULES)
    umbrella = (
        "//\n//  httplib.h  (umbrella header)\n//\n"
        "//  Aggregates the modular httplib declaration headers. Out-of-line\n"
        "//  implementations are compiled separately into httplib::httplib\n"
        "//  (src/*.cc); for a header-only single file, use scripts/amalgamate.py.\n"
        "//\n"
        "#ifndef CPPHTTPLIB_HTTPLIB_H\n#define CPPHTTPLIB_HTTPLIB_H\n\n"
        + inc_lines
        + "\n#endif // CPPHTTPLIB_HTTPLIB_H\n"
    )
    write_file(os.path.join(OUT_ROOT, "httplib.h"), umbrella)

    n_assigned = len(impl_claimed)
    print(f"declarations: {len(claimed)} lines across {len(MODULES)} modules")
    print(f"implementation: {len(impl_set)} lines; {n_assigned} peeled to "
          f"per-module .cc, {len(impl_set) - n_assigned} in src/httplib.cc")
    print("done.")


if __name__ == "__main__":
    main()
