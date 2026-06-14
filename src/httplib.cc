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
