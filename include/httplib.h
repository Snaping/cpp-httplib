#ifndef CPPHTTPLIB_HTTPLIB_H
#define CPPHTTPLIB_HTTPLIB_H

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

#endif // CPPHTTPLIB_HTTPLIB_H
