/* The core's unit tests' identity: fake_identity.c. */
#ifndef FAKE_IDENTITY_H
#define FAKE_IDENTITY_H

#define FAKE_IDENTITY_SERIAL "SX100-000300"

/* The serial number the next iotc_init() reads from the "IDevID". */
extern const char *fake_identity_serial;

#endif /* FAKE_IDENTITY_H */
