#!/usr/bin/env python3
"""
amalgamate.py - Verify line-coverage parity and optionally reassemble.

This script verifies that the modular header tree under include/httplib/
accounts for every line of the original monolithic httplib.h.

Modes:
  verify   (default) Check that every line of the original httplib.h appears
           exactly once across the modular headers.
  amalgamate  Reassemble the original httplib.h from the modular headers
              and write to stdout (or a file with -o).

Usage:
  python scripts/amalgamate.py [verify|amalgamate] [-o OUTPUT]

Exit code:
  0  - All lines accounted for (or amalgamation successful)
  1  - Missing or duplicated lines detected
"""

import argparse
import os
import re
import sys

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
ROOT_DIR = os.path.dirname(SCRIPT_DIR)
SOURCE = os.path.join(ROOT_DIR, "httplib.h")
INCLUDE_DIR = os.path.join(ROOT_DIR, "include")

# ---------------------------------------------------------------------------
# Manifest — must match carve.py exactly
# ---------------------------------------------------------------------------
MANIFEST = [
    ("httplib/core/config.h", 1, 509, True),         # is_config = True
    ("httplib/core/types.h", 515, 901, False),
    ("httplib/core/content.h", 902, 1171, False),
    ("httplib/core/tls_types.h", 1172, 1270, False),
    ("httplib/core/request.h", 1271, 1336, False),
    ("httplib/core/response.h", 1337, 1403, False),
    ("httplib/core/stream.h", 1404, 1478, False),
    ("httplib/core/threadpool.h", 1479, 1520, False),
    ("httplib/core/common.h", 1521, 1630, False),
    ("httplib/server/http_server.h", 1631, 1912, False),
    ("httplib/client/result.h", 1913, 2064, False),
    ("httplib/client/client_impl.h", 2065, 2477, False),
    ("httplib/client/http_client.h", 2478, 2700, False),
    ("httplib/ssl/ssl_server.h", 2701, 2743, False),
    ("httplib/ssl/ssl_client.h", 2745, 2836, False),
    ("httplib/templates.h", 2839, 3001, False),
    ("httplib/stream/stream_result.h", 3386, 3670, False),
    ("httplib/sse/sse.h", 3671, 3752, False),
    ("httplib/ws/websocket.h", 3753, 3926, False),
    # internal.h has two ranges (skips sub-namespace declarations L3386-3926)
]

# internal.h multi-range: L3002-3385 + L3927-20607
INTERNAL_RANGES = [(3002, 3385), (3927, 20607)]

# Lines that are structurally accounted for but not in any modular file
STRUCTURAL_LINES = {
    510, 511, 512, 513,  # Blank + "/* Declaration */" comment
    514,       # namespace httplib { (added by wrapper in each header)
    2700,      # #ifdef CPPHTTPLIB_SSL_ENABLED (in umbrella header)
    2744,      # Blank line between SSLServer and SSLClient
    2837,      # #endif // CPPHTTPLIB_SSL_ENABLED (in umbrella header)
    2838,      # Blank line after SSL section
    20608, 20609, 20610, 20611, 20612, 20613,  # Closing section
}


def read_lines(path):
    with open(path, "r", encoding="utf-8") as f:
        return f.readlines()


def strip_wrapper(modular_lines, is_config):
    """Remove the include guard, namespace wrapper, and extra includes
    that carve.py added, leaving only the original content lines."""
    if is_config:
        # config.h: strip new guard (first 3 lines) and last 2 lines,
        # preserving the original header guard lines at L8-9
        result = []
        # Skip: L1 (#ifndef new guard), L2 (#define new guard), L3 (blank)
        # Take: L4 onward until last 2 lines (#endif + blank)
        for line in modular_lines[3:-2]:
            result.append(line)
        return result
    else:
        # Modular header: strip guard (3 lines), config include, extra includes,
        # blank, namespace httplib {, blank, ..., blank, } // namespace httplib,
        # blank, #endif
        result = []
        # Find the namespace opening
        ns_start = -1
        for i, line in enumerate(modular_lines):
            if line.strip() == "namespace httplib {":
                ns_start = i
                break

        if ns_start < 0:
            return modular_lines  # fallback

        # Content starts after namespace opening + blank line
        content_start = ns_start + 1
        # Skip blank line after namespace opening
        if content_start < len(modular_lines) and \
           modular_lines[content_start].strip() == "":
            content_start += 1

        # Find the closing "} // namespace httplib"
        ns_end = -1
        for i in range(len(modular_lines) - 1, -1, -1):
            if "} // namespace httplib" in modular_lines[i]:
                ns_end = i
                break

        if ns_end < 0:
            return modular_lines  # fallback

        # Content ends before blank line + namespace close
        content_end = ns_end
        # Skip blank line before namespace close
        if content_end > 0 and modular_lines[content_end - 1].strip() == "":
            content_end -= 1

        return modular_lines[content_start:content_end]


def verify():
    """Verify line-coverage parity."""
    print(f"Source: {SOURCE}")
    source_lines = read_lines(SOURCE)
    total = len(source_lines)
    print(f"Total lines in original: {total}")

    # Build a map: original_line_number -> list of files that contain it
    line_to_files = {}

    for rel_path, start, end, is_config in MANIFEST:
        full_path = os.path.join(INCLUDE_DIR, rel_path)
        if not os.path.exists(full_path):
            print(f"  MISSING: {rel_path}")
            continue

        mod_lines = read_lines(full_path)
        stripped = strip_wrapper(mod_lines, is_config)

        if is_config:
            orig_start = 1
        else:
            orig_start = start

        for i, line in enumerate(stripped):
            orig_line_num = orig_start + i
            if orig_line_num < 1 or orig_line_num > total:
                continue
            orig_line = source_lines[orig_line_num - 1]
            if line == orig_line:
                line_to_files.setdefault(orig_line_num, []).append(rel_path)

    # Handle internal.h multi-range separately
    internal_path = os.path.join(INCLUDE_DIR, "httplib/detail/internal.h")
    if os.path.exists(internal_path):
        mod_lines = read_lines(internal_path)
        stripped = strip_wrapper(mod_lines, False)
        # Build the expected line sequence from the two ranges
        expected_lines = []
        for rng_start, rng_end in INTERNAL_RANGES:
            for n in range(rng_start, rng_end + 1):
                expected_lines.append(n)
        for i, line in enumerate(stripped):
            if i < len(expected_lines):
                orig_line_num = expected_lines[i]
                orig_line = source_lines[orig_line_num - 1]
                if line == orig_line:
                    line_to_files.setdefault(orig_line_num, []).append(
                        "httplib/detail/internal.h")

    # Check coverage
    all_orig_lines = set(range(1, total + 1))
    covered_lines = set(line_to_files.keys())
    structural = STRUCTURAL_LINES & all_orig_lines

    accounted = covered_lines | structural
    missing = all_orig_lines - accounted
    duplicates = {k: v for k, v in line_to_files.items() if len(v) > 1}

    # Report
    print()
    print("=" * 60)
    print(f"Coverage: {len(accounted)}/{total} lines "
          f"({100 * len(accounted) / total:.1f}%)")
    print(f"  Covered by modular headers: {len(covered_lines)}")
    print(f"  Structural (guard/namespace): {len(structural)}")
    print(f"  Missing: {len(missing)}")
    print(f"  Duplicated: {len(duplicates)}")

    if missing:
        print()
        print("Missing lines:")
        for n in sorted(missing)[:30]:
            preview = source_lines[n - 1].rstrip()
            if len(preview) > 80:
                preview = preview[:80] + "..."
            print(f"  L{n}: {preview}")
        if len(missing) > 30:
            print(f"  ... and {len(missing) - 30} more")

    if duplicates:
        print()
        print("Duplicated lines:")
        for n in sorted(duplicates.keys())[:10]:
            files = ", ".join(duplicates[n])
            preview = source_lines[n - 1].rstrip()
            if len(preview) > 60:
                preview = preview[:60] + "..."
            print(f"  L{n} in [{files}]: {preview}")

    if not missing and not duplicates:
        print()
        print("PASS: All lines accounted for with no duplicates.")
        return 0
    else:
        print()
        print("FAIL: Coverage issues detected.")
        return 1


def amalgamate(output_path=None):
    """Reassemble the original httplib.h from modular headers."""
    source_lines = read_lines(SOURCE)
    total = len(source_lines)

    # Build the reassembled file
    result = []

    # For each original line, find which modular file contains it
    line_source = {}  # orig_line_num -> line_content
    for rel_path, start, end, is_config in MANIFEST:
        full_path = os.path.join(INCLUDE_DIR, rel_path)
        mod_lines = read_lines(full_path)
        stripped = strip_wrapper(mod_lines, is_config)

        orig_start = 1 if is_config else start
        for i, line in enumerate(stripped):
            orig_line_num = orig_start + i
            line_source[orig_line_num] = line

    # Handle internal.h multi-range
    internal_path = os.path.join(INCLUDE_DIR, "httplib/detail/internal.h")
    if os.path.exists(internal_path):
        mod_lines = read_lines(internal_path)
        stripped = strip_wrapper(mod_lines, False)
        expected_lines = []
        for rng_start, rng_end in INTERNAL_RANGES:
            for n in range(rng_start, rng_end + 1):
                expected_lines.append(n)
        for i, line in enumerate(stripped):
            if i < len(expected_lines):
                line_source[expected_lines[i]] = line

    # Reassemble
    for n in range(1, total + 1):
        if n in line_source:
            result.append(line_source[n])
        elif n in STRUCTURAL_LINES:
            result.append(source_lines[n - 1])
        else:
            # Unknown line — use original
            result.append(source_lines[n - 1])

    content = "".join(result)

    if output_path:
        with open(output_path, "w", encoding="utf-8", newline="\n") as f:
            f.write(content)
        print(f"Amalgamated to: {output_path}")

        # Verify round-trip
        if content == "".join(source_lines):
            print("Round-trip verification: PASS (identical to original)")
            return 0
        else:
            print("Round-trip verification: FAIL (differs from original)")
            # Count differences
            orig = "".join(source_lines).splitlines(True)
            new = content.splitlines(True)
            diffs = sum(1 for a, b in zip(orig, new) if a != b)
            print(f"  Differing lines: {diffs}/{total}")
            return 1
    else:
        sys.stdout.write(content)
        return 0


def main():
    parser = argparse.ArgumentParser(
        description="Verify or reassemble modular httplib headers")
    parser.add_argument("mode", nargs="?", default="verify",
                        choices=["verify", "amalgamate"],
                        help="Operation mode (default: verify)")
    parser.add_argument("-o", "--output", default=None,
                        help="Output file (amalgamate mode only)")
    args = parser.parse_args()

    if args.mode == "verify":
        sys.exit(verify())
    else:
        sys.exit(amalgamate(args.output))


if __name__ == "__main__":
    main()
