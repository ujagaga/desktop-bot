#pragma once
#include <stdbool.h>
#include "esp_http_server.h"

/* Starts Wi-Fi (through the ESP32-WROOM co-processor): joins the saved
 * network, or runs the setup hotspot when there is none or it is not found. */
void wifi_start(void);

/* Registers the `wifi` console command. */
void wifi_register_command(void);

/* Registers the Wi-Fi setup page (/) and its endpoints on the port 80 server. */
void wifi_register_http(httpd_handle_t server);

/* True while joined to the saved network with an IP address. */
bool wifi_connected(void);

/* Redraws the Wi-Fi status screen (within a second), e.g. after another
 * screen was shown. */
void wifi_show_status(void);
