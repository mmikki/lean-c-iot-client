/*
 * The CAs of the server that the firmware's image brings (docs/api-design.md,
 * section 67): signed with it, so that an update can add one and drop one, and
 * the version says which CAs a device trusts. firmware/make_cas.py makes them
 * from the build's option IOTC_FW_CAS; without it there are none.
 */
#ifndef IOTC_FW_CAS_H
#define IOTC_FW_CAS_H

#include <stddef.h>

#include "iotc/iotc.h"

#define FW_CAS_MAX 4

extern const iotc_blob_t fw_cas[FW_CAS_MAX];   /* DER; the first fw_cas_count */
extern const size_t fw_cas_count;

#endif /* IOTC_FW_CAS_H */
