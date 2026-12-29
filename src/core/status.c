/*
 * Status names, for logs and tests (API-3).
 */
#include "iotc/iotc_types.h"

const char *iotc_status_name(iotc_status_t s)
{
    switch (s) {
    case IOTC_OK: return "IOTC_OK";
    case IOTC_E_ARG: return "IOTC_E_ARG";
    case IOTC_E_STATE: return "IOTC_E_STATE";
    case IOTC_E_FULL: return "IOTC_E_FULL";
    case IOTC_E_TOO_LARGE: return "IOTC_E_TOO_LARGE";
    case IOTC_E_GATED: return "IOTC_E_GATED";
    case IOTC_E_IDENTITY: return "IOTC_E_IDENTITY";
    case IOTC_E_NOT_FOUND: return "IOTC_E_NOT_FOUND";
    case IOTC_E_FORMAT: return "IOTC_E_FORMAT";
    case IOTC_E_INTERNAL: return "IOTC_E_INTERNAL";
    case IOTC_E_RATE: return "IOTC_E_RATE";
    }
    return "IOTC_E_?";
}
