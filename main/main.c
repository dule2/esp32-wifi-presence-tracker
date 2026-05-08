/**
 * ESP32 WiFi Presence Tracker
 * Detects household members by their smartphones using UDP mDNS "pokes" and ARP table lookups.
 * Reports status to a local Web Dashboard and Adafruit IO (MQTT).
 */

#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_wifi.h"
#include "esp_event.h"
#include "esp_log.h"
#include "nvs_flash.h"
#include "esp_netif.h"
#include "esp_http_server.h"
#include "lwip/sockets.h"
#include "lwip/etharp.h"
#include "lwip/netif.h"
#include "esp_timer.h"
#include "mqtt_client.h"

// Personal credentials stored in secrets.h (excluded from Git)
#include "secrets.h" 

static const char *TAG = "PRESENCE_TRACKER";

// Resident structure
typedef struct {
    char *name;
    char *ip;
    int64_t last_seen;
} occupant_t;

#define RESIDENT_COUNT 3
#define HOME_THRESHOLD_MS 300000 // 5 minutes tolerance

occupant_t residents[RESIDENT_COUNT] = OCCUPANTS_INITIALIZER;
bool last_status[RESIDENT_COUNT] = {false};
esp_mqtt_client_handle_t mqtt_client;
bool mqtt_connected = false;

/* MQTT Event Handler */
static void mqtt_event_handler(void *handler_args, esp_event_base_t base, int32_t event_id, void *event_data) {
    if (event_id == MQTT_EVENT_CONNECTED) {
        mqtt_connected = true;
        ESP_LOGI("MQTT", "Connected to Adafruit IO");
    } else if (event_id == MQTT_EVENT_DISCONNECTED) {
        mqtt_connected = false;
        ESP_LOGW("MQTT", "Disconnected from Adafruit IO");
    }
}

/* Initialize MQTT Client */
void mqtt_app_start() {
    esp_mqtt_client_config_t mqtt_cfg = {
        .broker.address.uri = "mqtt://io.adafruit.com",
        .broker.address.port = 1883,
        .credentials.username = IO_USERNAME,
        .credentials.authentication.password = IO_KEY,
    };
    mqtt_client = esp_mqtt_client_init(&mqtt_cfg);
    esp_mqtt_client_register_event(mqtt_client, ESP_EVENT_ANY_ID, mqtt_event_handler, NULL);
    esp_mqtt_client_start(mqtt_client);
}

/* Local Web Dashboard Handler */
esp_err_t root_handler(httpd_req_t *req) {
    int64_t now_ms = esp_timer_get_time() / 1000;
    
    // HTML Header with CSS and Auto-refresh
    const char *header = "<html><head><meta charset='UTF-8'><meta http-equiv='refresh' content='15'>"
                         "<style>body{font-family:sans-serif;background:#f4f4f9;display:flex;justify-content:center;padding:50px;}"
                         ".card{background:white;padding:20px;border-radius:12px;box-shadow:0 4px 15px rgba(0,0,0,0.1);width:350px;}"
                         "h1{text-align:center;color:#333;border-bottom:2px solid #eee;padding-bottom:10px;}"
                         "ul{list-style:none;padding:0;}li{display:flex;justify-content:space-between;align-items:center;padding:12px 0;border-bottom:1px solid #eee;}"
                         ".name{font-weight:bold;color:#555;}.status-box{display:flex;align-items:center;gap:10px;}"
                         ".time{font-size:11px;color:#999;font-style:italic;}.badge{padding:4px 8px;border-radius:20px;font-size:11px;font-weight:bold;}"
                         ".online{background:#e6fffa;color:#38b2ac;}.offline{background:#fff5f5;color:#e53e3e;}</style></head>"
                         "<body><div class='card'><h1>Home Presence</h1><ul>";

    httpd_resp_send_chunk(req, header, strlen(header));

    for (int i = 0; i < RESIDENT_COUNT; i++) {
        bool is_home = (now_ms - residents[i].last_seen) < HOME_THRESHOLD_MS;
        long last_seen_ago = (long)((now_ms - residents[i].last_seen) / 1000);
        char time_str[32];

        if (residents[i].last_seen == 0) strcpy(time_str, "Never seen");
        else if (is_home && last_seen_ago < 30) strcpy(time_str, "Just now");
        else if (last_seen_ago < 60) sprintf(time_str, "%lds ago", last_seen_ago);
        else sprintf(time_str, "%ldm ago", last_seen_ago / 60);

        char line[512];
        sprintf(line, "<li><span class='name'>%s</span><div class='status-box'><span class='time'>%s</span>"
                      "<span class='badge %s'>%s</span></div></li>",
                residents[i].name, time_str, is_home ? "online" : "offline", is_home ? "HOME" : "AWAY");
        httpd_resp_send_chunk(req, line, strlen(line));
    }

    const char *footer = "</ul></div></body></html>";
    httpd_resp_send_chunk(req, footer, strlen(footer));
    httpd_resp_send_chunk(req, NULL, 0);
    return ESP_OK;
}

/* Start Web Server */
void start_webserver() {
    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    httpd_handle_t server = NULL;
    if (httpd_start(&server, &config) == ESP_OK) {
        httpd_uri_t uri = { .uri = "/", .method = HTTP_GET, .handler = root_handler };
        httpd_register_uri_handler(server, &uri);
    }
}

/* WiFi Event Handler */
void wifi_event_handler(void* arg, esp_event_base_t base, int32_t id, void* data) {
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) esp_wifi_connect();
    else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) esp_wifi_connect();
    else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t* event = (ip_event_got_ip_t*) data;
        ESP_LOGI("WIFI", "Got IP: " IPSTR, IP2STR(&event->ip_info.ip));
    }
}

/* Main Detection Task */
void check_task(void *pv) {
    extern struct netif *netif_list;
    
    while(1) {
        int64_t now_ms = esp_timer_get_time() / 1000;
        struct netif *netif = netif_list;

        for (int i = 0; i < RESIDENT_COUNT; i++) {
            ip4_addr_t target_addr;
            ip4addr_aton(residents[i].ip, &target_addr);

            // 1. Force clear ARP cache for this IP
            etharp_cleanup_netif(netif);

            // 2. Poke device via UDP port 5353 (mDNS) to wake up WiFi chip
            struct sockaddr_in dest_addr = {
                .sin_addr.s_addr = target_addr.addr,
                .sin_family = AF_INET,
                .sin_port = htons(5353)
            };
            
            int sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
            if (sock >= 0) {
                sendto(sock, "p", 1, 0, (struct sockaddr *)&dest_addr, sizeof(dest_addr));
                close(sock);
            }

            vTaskDelay(pdMS_TO_TICKS(400)); // Wait for device to respond to ARP

            // 3. Check ARP table
            struct eth_addr *eth_ret;
            const ip4_addr_t *ip_ret;
            if (etharp_find_addr(netif, &target_addr, &eth_ret, &ip_ret) >= 0) {
                residents[i].last_seen = esp_timer_get_time() / 1000;
                ESP_LOGD(TAG, "%s is present", residents[i].name);
            }

            // 4. MQTT Reporting (Only on status change)
            bool is_home_now = (now_ms - residents[i].last_seen) < HOME_THRESHOLD_MS;
            if (is_home_now != last_status[i]) {
                if (mqtt_connected) {
                    char topic[128];
                    sprintf(topic, "%s/feeds/%s", IO_USERNAME, residents[i].name);
                    const char *payload = is_home_now ? "1" : "0";
                    esp_mqtt_client_publish(mqtt_client, topic, payload, 0, 1, 0);
                    last_status[i] = is_home_now;
                    ESP_LOGI("MQTT", "Status changed for %s: %s", residents[i].name, payload);
                }
            }
        }
        vTaskDelay(pdMS_TO_TICKS(15000)); // Scan interval
    }
}

void app_main(void) {
    ESP_ERROR_CHECK(nvs_flash_init());
    esp_netif_init();
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    esp_netif_create_default_wifi_sta();

    esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID, &wifi_event_handler, NULL, NULL);
    esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_GOT_IP, &wifi_event_handler, NULL, NULL);

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    esp_wifi_init(&cfg);
    wifi_config_t wifi_config = { .sta = { .ssid = WIFI_SSID, .password = WIFI_PASS } };
    esp_wifi_set_mode(WIFI_MODE_STA);
    esp_wifi_set_config(WIFI_IF_STA, &wifi_config);
    esp_wifi_start();

    vTaskDelay(pdMS_TO_TICKS(5000)); // Wait for WiFi stability
    mqtt_app_start();
    start_webserver();
    xTaskCreate(check_task, "check_task", 4096, NULL, 5, NULL);
}