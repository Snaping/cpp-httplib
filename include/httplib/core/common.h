#ifndef CPPHTTPLIB_CORE_COMMON_H
#define CPPHTTPLIB_CORE_COMMON_H

#include "httplib/core/config.h"
#include "httplib/core/types.h"
#include "httplib/core/request.h"
#include "httplib/core/response.h"
#include "httplib/core/stream.h"

namespace httplib {

using Logger = std::function<void(const Request &, const Response &)>;

// Forward declaration for Error type
enum class Error;
using ErrorLogger = std::function<void(const Error &, const Request *)>;

using SocketOptions = std::function<void(socket_t sock)>;

void default_socket_options(socket_t sock);

bool set_socket_opt(socket_t sock, int level, int optname, int optval);

const char *status_message(int status);

std::string to_string(Error error);

std::ostream &operator<<(std::ostream &os, const Error &obj);

std::string get_bearer_token_auth(const Request &req);

} // namespace httplib

#endif // CPPHTTPLIB_CORE_COMMON_H
