//
//  httplib.h  (umbrella header)
//
//  Aggregates the modular httplib declaration headers. Out-of-line
//  implementations are compiled separately into httplib::httplib
//  (src/*.cc); for a header-only single file, use scripts/amalgamate.py.
//
#ifndef CPPHTTPLIB_HTTPLIB_H
#define CPPHTTPLIB_HTTPLIB_H

#include "httplib/core/config.h"
#include "httplib/core/types.h"
#include "httplib/core/content.h"
#include "httplib/ssl/ssl_types.h"
#include "httplib/core/request.h"
#include "httplib/core/response.h"
#include "httplib/core/stream.h"
#include "httplib/core/threadpool.h"
#include "httplib/core/common.h"
#include "httplib/detail/internal.h"
#include "httplib/server/http_server.h"
#include "httplib/core/result.h"
#include "httplib/client/client_connection.h"
#include "httplib/detail/client.h"
#include "httplib/client/client_impl.h"
#include "httplib/client/http_client.h"
#include "httplib/ssl/ssl_manager.h"
#include "httplib/core/timeouts.h"
#include "httplib/core/utility.h"
#include "httplib/detail/helpers.h"
#include "httplib/ssl/ssl_impl_types.h"
#include "httplib/client/stream_api.h"
#include "httplib/sse/sse.h"
#include "httplib/ws/websocket.h"

#endif // CPPHTTPLIB_HTTPLIB_H
