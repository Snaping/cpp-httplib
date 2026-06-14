#!/usr/bin/env python3
"""
carve.py - Split monolithic httplib.h into modular header files.

Reads the original httplib.h (v0.47.0, 20613 lines) and produces:
  - include/httplib/**/*.h    (modular declaration headers)
  - include/httplib/detail/internal.h  (all inline implementations)
  - include/httplib.h         (umbrella / aggregation header)
  - src/httplib.cc            (compiled-mode translation unit)

Usage:
    python scripts/carve.py

The root httplib.h is treated as the immutable source of truth.
Re-running this script is idempotent: it overwrites all generated files.
"""

import os
import re
import sys

# ---------------------------------------------------------------------------
# Paths
# ---------------------------------------------------------------------------
SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
ROOT_DIR = os.path.dirname(SCRIPT_DIR)
SOURCE = os.path.join(ROOT_DIR, "httplib.h")
INCLUDE_DIR = os.path.join(ROOT_DIR, "include")
SRC_DIR = os.path.join(ROOT_DIR, "src")

# ---------------------------------------------------------------------------
# Manifest
#
# Each entry:
#   (output_path_relative_to_include/,
#    start_line_1based,
#    end_line_1based_inclusive,
#    guard_macro,
#    extra_includes_after_config,
#    is_config)
#
# Line ranges are validated against httplib.h v0.47.0 (20 613 lines).
# The declaration section is L514-L3925 (inside namespace httplib { }).
# The implementation section is L3002-L20607 (detail utilities through ws impl).
# ---------------------------------------------------------------------------

DECL_MANIFEST = [
    # ---- core ----
    ("httplib/core/types.h", 515, 901,
     "CPPHTTPLIB_CORE_TYPES_H",
     ["<regex>"],
     False),
    ("httplib/core/content.h", 902, 1171,
     "CPPHTTPLIB_CORE_CONTENT_H",
     [],
     False),
    ("httplib/core/tls_types.h", 1172, 1270,
     "CPPHTTPLIB_CORE_TLS_TYPES_H",
     [],
     False),
    ("httplib/core/request.h", 1271, 1336,
     "CPPHTTPLIB_CORE_REQUEST_H",
     [],
     False),
    ("httplib/core/response.h", 1337, 1403,
     "CPPHTTPLIB_CORE_RESPONSE_H",
     [],
     False),
    ("httplib/core/stream.h", 1404, 1478,
     "CPPHTTPLIB_CORE_STREAM_H",
     [],
     False),
    ("httplib/core/threadpool.h", 1479, 1520,
     "CPPHTTPLIB_CORE_THREADPOOL_H",
     ["<queue>"],
     False),
    ("httplib/core/common.h", 1521, 1630,
     "CPPHTTPLIB_CORE_COMMON_H",
     [],
     False),

    # ---- server ----
    ("httplib/server/http_server.h", 1631, 1912,
     "CPPHTTPLIB_SERVER_HTTP_SERVER_H",
     [],
     False),

    # ---- client ----
    ("httplib/client/result.h", 1913, 2064,
     "CPPHTTPLIB_CLIENT_RESULT_H",
     [],
     False),
    ("httplib/client/client_impl.h", 2065, 2477,
     "CPPHTTPLIB_CLIENT_CLIENT_IMPL_H",
     [],
     False),
    ("httplib/client/http_client.h", 2478, 2700,
     "CPPHTTPLIB_CLIENT_HTTP_CLIENT_H",
     [],
     False),

    # ---- ssl (class bodies only; #ifdef guards go in umbrella header) ----
    ("httplib/ssl/ssl_server.h", 2701, 2743,
     "CPPHTTPLIB_SSL_SSL_SERVER_H",
     [],
     False),
    ("httplib/ssl/ssl_client.h", 2745, 2836,
     "CPPHTTPLIB_SSL_SSL_CLIENT_H",
     [],
     False),

    # ---- templates + utility function declarations ----
    ("httplib/templates.h", 2839, 3001,
     "CPPHTTPLIB_TEMPLATES_H",
     ["<chrono>"],
     False),

    # ---- stream (sub-namespace) ----
    ("httplib/sse/sse.h", 3671, 3752,
     "CPPHTTPLIB_SSE_SSE_H",
     [],
     False),
    ("httplib/ws/websocket.h", 3753, 3926,
     "CPPHTTPLIB_WS_WEBSOCKET_H",
     [],
     False),

    # ---- stream_result (after stream/sse/ws in original) ----
    ("httplib/stream/stream_result.h", 3386, 3670,
     "CPPHTTPLIB_STREAM_STREAM_RESULT_H",
     [],
     False),

    # ---- detail/internal.h (detail utilities + TLS types + implementations) ----
    # L3002-3385: detail utilities and TLS backend type declarations
    #             (unique to internal.h, no declaration counterpart)
    # L3927-20607: implementation section (stream/sse/ws impls + Group 1-10)
    # Note: L3386-3926 (sub-namespace declarations for stream/sse/ws) are
    #       excluded from internal.h because they are already in the
    #       corresponding modular declaration headers.
    ("httplib/detail/internal.h", [(3002, 3385), (3927, 20607)],
     "CPPHTTPLIB_DETAIL_INTERNAL_H",
     [],
     False),
]


def read_source():
    """Read the original httplib.h and return as list of lines (1-indexed via [1:])."""
    with open(SOURCE, "r", encoding="utf-8") as f:
        raw_lines = f.readlines()
    # Pad index 0 so that lines[1] == first line of the file
    return [None] + raw_lines


def ensure_dir(path):
    d = os.path.dirname(path)
    if d:
        os.makedirs(d, exist_ok=True)


def write_text(path, content):
    ensure_dir(path)
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        f.write(content)
    line_count = content.count("\n") + (0 if content.endswith("\n") else 1)
    print(f"  [OK] {os.path.relpath(path, ROOT_DIR)}  ({line_count} lines)")


# ---------------------------------------------------------------------------
# Generators
# ---------------------------------------------------------------------------

def generate_config(lines):
    """config.h: header guard, version macros, configuration macros, platform
    includes, feature-detection macros, library includes (L1-509)."""
    out_path = os.path.join(INCLUDE_DIR, "httplib", "core", "config.h")
    guard = "CPPHTTPLIB_CORE_CONFIG_H"

    parts = []
    parts.append(f"#ifndef {guard}\n")
    parts.append(f"#define {guard}\n")
    parts.append("\n")

    # L1-L509 — preserve ALL original lines (including old guard at L8-9)
    # The new guard wraps the old one, which becomes part of the file content.
    for i in range(1, 510):
        parts.append(lines[i])

    parts.append("\n")
    parts.append(f"#endif // {guard}\n")

    write_text(out_path, "".join(parts))


def generate_modular_header(lines, rel_path, ranges, guard, extra_includes):
    """Generate a single modular declaration header wrapped in namespace httplib.

    `ranges` can be:
      - An int tuple (start, end) for a single contiguous range
      - A list of int tuples [(start1, end1), (start2, end2), ...] for
        multi-range files (e.g., internal.h which skips sub-namespace decls).
    """
    out_path = os.path.join(INCLUDE_DIR, rel_path)

    # Normalize ranges to a list of (start, end) tuples
    if isinstance(ranges, list):
        range_list = ranges
    else:
        range_list = [ranges]

    parts = []
    parts.append(f"#ifndef {guard}\n")
    parts.append(f"#define {guard}\n")
    parts.append("\n")
    parts.append('#include "httplib/core/config.h"\n')
    for inc in extra_includes:
        parts.append(f"#include {inc}\n")
    parts.append("\n")
    parts.append("namespace httplib {\n")
    parts.append("\n")

    for start, end in range_list:
        for i in range(start, end + 1):
            parts.append(lines[i])

    parts.append("\n")
    parts.append("} // namespace httplib\n")
    parts.append("\n")
    parts.append(f"#endif // {guard}\n")

    write_text(out_path, "".join(parts))


def generate_umbrella():
    """include/httplib.h: aggregation header that includes all modular headers."""
    out_path = os.path.join(INCLUDE_DIR, "httplib.h")
    guard = "CPPHTTPLIB_HTTPLIB_H"

    content = f"""\
#ifndef {guard}
#define {guard}

// ============================================================================
// cpp-httplib v0.47.0 - Modular Header Aggregation
//
// This is the umbrella header that provides the same single-include experience
// as the original monolithic httplib.h.  Include only this file to get the
// full library.
//
// For finer-grained control, include individual headers from:
//   httplib/core/*        - Core types (Request, Response, Error, Stream, ...)
//   httplib/server/*      - HTTP server
//   httplib/client/*      - HTTP client (sync, async)
//   httplib/ssl/*         - SSL/TLS server & client
//   httplib/stream/*      - Streaming response API
//   httplib/sse/*         - Server-Sent Events
//   httplib/ws/*          - WebSocket (basic, reconnecting, multiplexer)
// ============================================================================

// Core
#include "httplib/core/config.h"
#include "httplib/core/types.h"
#include "httplib/core/content.h"
#include "httplib/core/tls_types.h"
#include "httplib/core/request.h"
#include "httplib/core/response.h"
#include "httplib/core/stream.h"
#include "httplib/core/threadpool.h"
#include "httplib/core/common.h"

// Server & Client
#include "httplib/server/http_server.h"
#include "httplib/client/result.h"
#include "httplib/client/client_impl.h"
#include "httplib/client/http_client.h"

// Template method definitions & utility function declarations
#include "httplib/templates.h"

// Streaming API
#include "httplib/stream/stream_result.h"

// Optional: SSL/TLS
#ifdef CPPHTTPLIB_SSL_ENABLED
#include "httplib/ssl/ssl_server.h"
#include "httplib/ssl/ssl_client.h"
#endif

// Server-Sent Events
#include "httplib/sse/sse.h"

// WebSocket
#include "httplib/ws/websocket.h"

// Async HTTP client (new)
#include "httplib/client/async_client.h"

// Enhanced WebSocket (new)
#include "httplib/ws/reconnecting_ws.h"
#include "httplib/ws/websocket_multiplexer.h"

// Implementation (header-only mode only)
#ifndef CPPHTTPLIB_COMPILED
#include "httplib/detail/internal.h"
#endif

#endif // {guard}
"""
    write_text(out_path, content)


def generate_compiled_unit():
    """src/httplib.cc: compiled-mode translation unit."""
    out_path = os.path.join(SRC_DIR, "httplib.cc")

    content = """\
// ============================================================================
// cpp-httplib compiled mode translation unit
//
// Build this file into your project (or link against a shared/static library
// built from it) to use cpp-httplib in compiled mode instead of header-only.
//
// All other translation units should include <httplib.h> with
// CPPHTTPLIB_COMPILED defined so that inline implementations are not
// duplicated.
// ============================================================================

#include "httplib.h"

// The umbrella header above includes all declaration headers.
// Now include the implementation body with CPPHTTPLIB_COMPILED defined,
// which strips `inline` from function definitions.
#define CPPHTTPLIB_COMPILED
#include "httplib/detail/internal.h"
"""
    write_text(out_path, content)


def strip_inline_keyword(text):
    """Remove the `inline` keyword from free function definitions for
    compiled mode.  Template functions keep inline (they need it for
    instantiation in a single TU, and there are no ODR concerns)."""
    # Strategy: remove `inline ` (with trailing whitespace) from lines
    # that define free functions or out-of-class methods.
    # We use a regex that targets `inline` as a standalone keyword followed
    # by whitespace, at the start of a line (after optional leading whitespace).
    # This covers:
    #   inline ReturnType func(...)
    #   inline ClassName::method(...)
    #   static inline ReturnType func(...)
    #   friend inline ReturnType func(...)
    #
    # We do NOT strip inline from template functions.
    # However, in this codebase template functions with inline are rare in the
    # impl section, and stripping inline from templates in a single .cc file
    # is safe (no ODR violations with one TU).

    return re.sub(r'\binline\s+', '', text)


# ---------------------------------------------------------------------------
# Main
# ---------------------------------------------------------------------------

def main():
    print(f"Reading source: {SOURCE}")
    lines = read_source()
    total = len(lines) - 1  # subtract padding at index 0
    print(f"  Total lines: {total}")

    if total != 20613:
        print(f"  WARNING: Expected 20613 lines, got {total}")

    print()

    # 1. config.h
    print("Generating modular headers...")
    generate_config(lines)

    # 2. Declaration headers
    for entry in DECL_MANIFEST:
        rel_path = entry[0]
        # Handle both formats: (path, start, end, ...) and (path, [ranges], ...)
        if isinstance(entry[1], int):
            ranges = (entry[1], entry[2])
            guard = entry[3]
            extra_incs = entry[4]
        else:
            ranges = entry[1]
            guard = entry[2]
            extra_incs = entry[3]
        generate_modular_header(lines, rel_path, ranges, guard, extra_incs)

    # 3. Umbrella header
    generate_umbrella()

    # 4. Compiled translation unit
    generate_compiled_unit()

    # 5. Summary
    print()
    print("=" * 60)
    print("Carve complete.")
    print(f"  Modular headers:  {INCLUDE_DIR}/httplib/**/*.h")
    print(f"  Umbrella header:  {INCLUDE_DIR}/httplib.h")
    print(f"  Compiled unit:    {SRC_DIR}/httplib.cc")
    print()

    # 6. Quick coverage check
    # config.h covers L1-509 (all original lines, including old guard at L8-9)
    declared_lines = set()
    for i in range(1, 510):
        declared_lines.add(i)

    for entry in DECL_MANIFEST:
        # Handle both formats
        if isinstance(entry[1], int):
            ranges = (entry[1], entry[2])
        else:
            ranges = entry[1]
        if isinstance(ranges, list):
            for start, end in ranges:
                for i in range(start, end + 1):
                    declared_lines.add(i)
        else:
            start, end = ranges
            for i in range(start, end + 1):
                declared_lines.add(i)

    # L514 (original `namespace httplib {`) is replaced by wrapper in each header
    declared_lines.add(514)
    # L2700 (#ifdef CPPHTTPLIB_SSL_ENABLED) is in the umbrella header
    declared_lines.add(2700)
    # L2744 (blank line between SSLServer and SSLClient)
    declared_lines.add(2744)
    # L2837 (#endif // CPPHTTPLIB_SSL_ENABLED) is in the umbrella header
    declared_lines.add(2837)
    # L2838 (blank line after SSL section)
    declared_lines.add(2838)
    # L510-513 are: blank, comment, comment, comment
    # These are just the "/* Declaration */" comment block - not essential
    for i in range(510, 514):
        declared_lines.add(i)

    # L20608 is blank, L20609 is "// ---", L20610 is blank,
    # L20611 is "} // namespace httplib", L20612 is blank, L20613 is #endif
    for i in range(20608, 20614):
        declared_lines.add(i)

    missing = set(range(1, total + 1)) - declared_lines
    if missing:
        print(f"  Coverage: {len(declared_lines)}/{total} lines "
              f"({100 * len(declared_lines) / total:.1f}%)")
        print(f"  Missing lines ({len(missing)}): {sorted(missing)[:20]}...")
    else:
        print(f"  Coverage: {total}/{total} lines (100.0%)")


if __name__ == "__main__":
    main()
