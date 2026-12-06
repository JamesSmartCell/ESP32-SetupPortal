/**
 * Arduino-ESP32 3.x prebuilt lwIP expects lwip_hook_ip6_input.
 * The Network library normally supplies it, but pure-IDF SoftAP apps that never
 * pull Network/WiFi C++ may otherwise fail to link. Provide a weak fallback
 * that leaves IPv6 processing to lwIP (return 0 = not consumed).
 */
#if defined(ARDUINO) || defined(ARDUINO_ARCH_ESP32)

#include "lwip/netif.h"
#include "lwip/pbuf.h"

int lwip_hook_ip6_input(struct pbuf *p, struct netif *inp) __attribute__((weak));

int lwip_hook_ip6_input(struct pbuf *p, struct netif *inp)
{
    (void)p;
    (void)inp;
    return 0;
}

#endif /* ARDUINO */
