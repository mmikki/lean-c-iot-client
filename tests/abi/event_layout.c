/*
 * The firmware build compiles this for the Cortex-M4, so MQTT-11's layout
 * promise is checked on the devices' ABI (event_layout.h). Nothing here is
 * linked.
 */
#include "event_layout.h"
