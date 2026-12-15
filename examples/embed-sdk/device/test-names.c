/* Service names must not collide with generated record types or operations. */
#include "device.h"

int main(void)
{
    TilefinchBridgeConfig config;
    return !tf_device_config(&config) || config.method_count != 2 ||
        config.event_count != 2 || strcmp(config.methods[0], "reply") ||
        strcmp(config.methods[1], "request") || strcmp(config.events[0], "send") ||
        strcmp(config.events[1], "value");
}
