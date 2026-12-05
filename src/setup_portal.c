#include "esp32_setup_portal.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "esp_event.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_random.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lwip/sockets.h"
#include "setup_portal_config.h"
#include "setup_portal_timeout.h"
#include "setup_portal_util.h"

#if defined(ARDUINO) || defined(ARDUINO_ARCH_ESP32)
#include "lwip/netif.h"
#include "lwip/pbuf.h"

/* Satisfy Arduino-ESP32 3.x lwIP when Network.cpp is not linked. */
int lwip_hook_ip6_input(struct pbuf *p, struct netif *inp) __attribute__((weak));
int lwip_hook_ip6_input(struct pbuf *p, struct netif *inp)
{
    (void)p;
    (void)inp;
    return 0;
}
#endif

static const char *TAG = "setup_portal";

#define SETUP_AP_IP "192.168.4.1"
#define DNS_PORT    53
#define SCAN_MAX    24
#define PAGE_BUF    12288

static const char s_captive_uri[] = "http://" SETUP_AP_IP;

typedef struct {
    setup_portal_config_t cfg;
    setup_portal_storage_t *storage;
    setup_portal_timeout_t timeout;
    httpd_handle_t httpd;
    volatile bool dns_run;
    volatile bool done;
    volatile bool exit_ok;
    volatile int ap_clients;
#if SETUP_PORTAL_ENABLE_WIFI_SCAN
    SemaphoreHandle_t scan_mu;
    char scan_json[2048];
    bool scan_ready;
#endif
    char ap_ssid[33];
} portal_runtime_t;

static portal_runtime_t *s_rt;

#if SETUP_PORTAL_ENABLE_DIAG_CONSENT
static const setup_portal_field_t s_diag_field = {
    .id = "diag",
    .label = "Send anonymous diagnostics - used for finding hidden ZigBee settings on "
             "devices and crash/error reporting",
    .type = SETUP_PORTAL_FIELD_CHECKBOX,
    .visible = true,
    .default_checked = true,
    .placeholder = NULL,
};

const setup_portal_field_t *setup_portal_field_diag_consent(void)
{
    return &s_diag_field;
}
#endif

#if SETUP_PORTAL_ENABLE_MQTT_FIELDS
void setup_portal_fields_mqtt(setup_portal_field_t out[3], bool visible)
{
    if (!out) {
        return;
    }
    out[0] = (setup_portal_field_t){
        .id = "mhost",
        .label = "MQTT host (IP or name)",
        .type = SETUP_PORTAL_FIELD_TEXT,
        .visible = visible,
        .placeholder = "e.g. 192.168.1.10",
    };
    out[1] = (setup_portal_field_t){
        .id = "muser",
        .label = "MQTT username",
        .type = SETUP_PORTAL_FIELD_TEXT,
        .visible = visible,
    };
    out[2] = (setup_portal_field_t){
        .id = "mpass",
        .label = "MQTT password",
        .type = SETUP_PORTAL_FIELD_PASSWORD,
        .visible = visible,
    };
}
#endif

void setup_portal_config_init(setup_portal_config_t *cfg)
{
    if (!cfg) {
        return;
    }
    memset(cfg, 0, sizeof(*cfg));
    cfg->ap_ssid_prefix = SETUP_PORTAL_DEFAULT_AP_PREFIX;
    cfg->ap_password = "";
    cfg->app_name = "Device";
    cfg->timeout_ms = SETUP_PORTAL_DEFAULT_TIMEOUT_MS;
    cfg->storage = setup_portal_storage_nvs_get();
    cfg->restart_on_done = true;
}

static uint32_t now_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000ULL);
}

static bool ap_has_clients(void)
{
    return s_rt && s_rt->ap_clients > 0;
}

static void build_ap_ssid(char *out, size_t out_sz, const char *prefix)
{
    uint8_t mac[6] = {0};
    (void)esp_read_mac(mac, ESP_MAC_WIFI_SOFTAP);
    /* Mix in esp_random so twin boards with colliding last-octets are rarer. */
    uint32_t r = esp_random();
    snprintf(out, out_sz, "%s-%02X%02X", prefix && prefix[0] ? prefix : SETUP_PORTAL_DEFAULT_AP_PREFIX,
             mac[4] ^ (uint8_t)(r >> 8), mac[5]);
}

#if SETUP_PORTAL_ENABLE_WIFI_SCAN
static void json_escape_ssid(char *dst, size_t dst_sz, const char *src)
{
    setup_portal_json_escape(dst, dst_sz, src);
}

static void rebuild_scan_json(portal_runtime_t *rt)
{
    uint16_t ap_num = SCAN_MAX;
    wifi_ap_record_t *recs = calloc(SCAN_MAX, sizeof(*recs));
    if (!recs) {
        return;
    }
    if (esp_wifi_scan_get_ap_records(&ap_num, recs) != ESP_OK) {
        free(recs);
        return;
    }

    typedef struct {
        char ssid[33];
        int8_t rssi;
        bool enc;
    } net_t;
    net_t nets[SCAN_MAX];
    int ncount = 0;
    for (int i = 0; i < (int)ap_num; ++i) {
        if (!recs[i].ssid[0]) {
            continue;
        }
        int found = -1;
        for (int j = 0; j < ncount; ++j) {
            if (strcmp(nets[j].ssid, (const char *)recs[i].ssid) == 0) {
                found = j;
                break;
            }
        }
        bool enc = recs[i].authmode != WIFI_AUTH_OPEN;
        if (found < 0 && ncount < SCAN_MAX) {
            snprintf(nets[ncount].ssid, sizeof(nets[ncount].ssid), "%s", (const char *)recs[i].ssid);
            nets[ncount].rssi = recs[i].rssi;
            nets[ncount].enc = enc;
            ncount++;
        } else if (found >= 0 && recs[i].rssi > nets[found].rssi) {
            nets[found].rssi = recs[i].rssi;
            nets[found].enc = enc;
        }
    }
    free(recs);

    for (int i = 0; i < ncount; ++i) {
        int best = i;
        for (int j = i + 1; j < ncount; ++j) {
            if (nets[j].rssi > nets[best].rssi) {
                best = j;
            }
        }
        if (best != i) {
            net_t tmp = nets[i];
            nets[i] = nets[best];
            nets[best] = tmp;
        }
    }

    char *out = rt->scan_json;
    size_t left = sizeof(rt->scan_json);
    int wr = snprintf(out, left, "{\"scanning\":false,\"networks\":[");
    if (wr < 0 || (size_t)wr >= left) {
        return;
    }
    out += wr;
    left -= (size_t)wr;

    for (int i = 0; i < ncount; ++i) {
        char esc[80];
        json_escape_ssid(esc, sizeof(esc), nets[i].ssid);
        wr = snprintf(out, left, "%s{\"ssid\":\"%s\",\"rssi\":%d,\"encrypted\":%s}", i ? "," : "", esc,
                      (int)nets[i].rssi, nets[i].enc ? "true" : "false");
        if (wr < 0 || (size_t)wr >= left) {
            break;
        }
        out += wr;
        left -= (size_t)wr;
    }
    snprintf(out, left, "]}");
    rt->scan_ready = true;
}

static void scan_task(void *arg)
{
    portal_runtime_t *rt = arg;
    while (rt && !rt->done) {
        wifi_scan_config_t cfg = {
            .ssid = NULL,
            .bssid = NULL,
            .channel = 0,
            .show_hidden = false,
            .scan_type = WIFI_SCAN_TYPE_ACTIVE,
        };
        if (esp_wifi_scan_start(&cfg, true) == ESP_OK) {
            if (rt->scan_mu && xSemaphoreTake(rt->scan_mu, pdMS_TO_TICKS(2000)) == pdTRUE) {
                rebuild_scan_json(rt);
                xSemaphoreGive(rt->scan_mu);
            }
        }
        vTaskDelay(pdMS_TO_TICKS(12000));
    }
    vTaskDelete(NULL);
}

static esp_err_t get_scan(httpd_req_t *req)
{
    portal_runtime_t *rt = s_rt;
    char buf[2048];
    if (rt && rt->scan_mu && xSemaphoreTake(rt->scan_mu, pdMS_TO_TICKS(500)) == pdTRUE) {
        if (rt->scan_ready) {
            snprintf(buf, sizeof(buf), "%s", rt->scan_json);
        } else {
            snprintf(buf, sizeof(buf), "{\"scanning\":true,\"networks\":[]}");
        }
        xSemaphoreGive(rt->scan_mu);
    } else {
        snprintf(buf, sizeof(buf), "{\"scanning\":true,\"networks\":[]}");
    }
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_send(req, buf, HTTPD_RESP_USE_STRLEN);
    return ESP_OK;
}
#endif /* SETUP_PORTAL_ENABLE_WIFI_SCAN */

static int append(char *buf, size_t buf_sz, int *used, const char *fmt, ...)
{
    if (*used < 0 || (size_t)*used >= buf_sz) {
        return -1;
    }
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf + *used, buf_sz - (size_t)*used, fmt, ap);
    va_end(ap);
    if (n < 0) {
        return -1;
    }
    if ((size_t)(*used + n) >= buf_sz) {
        *used = (int)buf_sz;
        return -1;
    }
    *used += n;
    return n;
}

static esp_err_t send_form(httpd_req_t *req)
{
    portal_runtime_t *rt = s_rt;
    if (!rt) {
        return ESP_FAIL;
    }

    char *page = malloc(PAGE_BUF);
    if (!page) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "oom");
        return ESP_FAIL;
    }

    char ssid[33] = {0};
    bool has_wpass = false;
    (void)rt->storage->load_wifi(rt->storage->ctx, ssid, sizeof(ssid), &has_wpass);
    char ssid_esc[96];
    setup_portal_html_escape(ssid_esc, sizeof(ssid_esc), ssid);

    const char *app = rt->cfg.app_name ? rt->cfg.app_name : "Device";
    char app_esc[64];
    setup_portal_html_escape(app_esc, sizeof(app_esc), app);

    int used = 0;
    append(page, PAGE_BUF, &used,
           "<!DOCTYPE html><html><head><meta charset=utf-8>"
           "<meta name=viewport content=\"width=device-width,initial-scale=1\">"
           "<title>%s Setup</title>"
           "<style>"
           "body{font-family:system-ui,sans-serif;max-width:26rem;margin:1.2rem auto;padding:0 1rem;"
           "background:#f5f5f5;color:#222}"
           ".box{background:#fff;padding:1.1rem 1.2rem;border-radius:8px;box-shadow:0 1px 3px rgba(0,0,0,.08)}"
           "h1{font-size:1.25rem;margin:0 0 .2rem}"
           ".sub{color:#666;font-size:.9rem;margin:0 0 1rem;word-break:break-all}"
           "h2{font-size:1rem;margin:1.2rem 0 .4rem;border-bottom:1px solid #ddd;padding-bottom:.25rem}"
           "label{display:block;margin:.7rem 0 .2rem;font-weight:600;font-size:.9rem}"
           "input,select{width:100%%;box-sizing:border-box;padding:.55rem;font-size:1rem;"
           "border:1px solid #ccc;border-radius:4px}"
           "label.check{display:flex;align-items:flex-start;gap:.55rem;margin:1rem 0;font-weight:400}"
           "label.check input{width:auto;margin-top:.2rem}"
           "button.primary{margin-top:1.1rem;width:100%%;padding:.75rem;font-size:1rem;border:0;"
           "border-radius:4px;background:#28a745;color:#fff;cursor:pointer}"
           "p.hint{color:#555;font-size:.85rem}"
           "</style></head><body><div class=box>"
           "<h1>%s Setup</h1>",
           app_esc, app_esc);

    if (rt->cfg.device_address && rt->cfg.device_address[0]) {
        char addr_esc[96];
        setup_portal_html_escape(addr_esc, sizeof(addr_esc), rt->cfg.device_address);
        append(page, PAGE_BUF, &used, "<p class=sub>Device %s</p>", addr_esc);
    } else {
        append(page, PAGE_BUF, &used, "<p class=sub>Connect to Wi-Fi</p>");
    }

#if SETUP_PORTAL_ENABLE_WIFI_SCAN
    append(page, PAGE_BUF, &used,
           "<form id=f method=post action=/done>"
           "<h2>Wi-Fi</h2>"
           "<label>Network</label>"
           "<select id=net name=ssid_sel><option value=\"\">-- Scanning… --</option></select>"
           "<label>Or enter SSID</label>"
           "<input id=ssid name=ssid value=\"%s\" autocomplete=off required>"
           "<label>Wi-Fi password</label>"
           "<input id=wpass name=wpass type=password value=\"\" placeholder=\"%s\" autocomplete=new-password>",
           ssid_esc, has_wpass ? "saved — leave blank to keep" : "");
#else
    append(page, PAGE_BUF, &used,
           "<form id=f method=post action=/done>"
           "<h2>Wi-Fi</h2>"
           "<label>SSID</label>"
           "<input id=ssid name=ssid value=\"%s\" autocomplete=off required>"
           "<label>Wi-Fi password</label>"
           "<input id=wpass name=wpass type=password value=\"\" placeholder=\"%s\" autocomplete=new-password>",
           ssid_esc, has_wpass ? "saved — leave blank to keep" : "");
#endif

    if (rt->cfg.fields && rt->cfg.field_count) {
        bool any = false;
        for (size_t i = 0; i < rt->cfg.field_count; ++i) {
            if (rt->cfg.fields[i].visible && rt->cfg.fields[i].id) {
                any = true;
                break;
            }
        }
        if (any) {
            append(page, PAGE_BUF, &used, "<h2>Options</h2>");
        }
        for (size_t i = 0; i < rt->cfg.field_count; ++i) {
            const setup_portal_field_t *f = &rt->cfg.fields[i];
            if (!f->visible || !f->id) {
                continue;
            }
            char id_esc[48], label_esc[200];
            setup_portal_html_escape(id_esc, sizeof(id_esc), f->id);
            setup_portal_html_escape(label_esc, sizeof(label_esc), f->label ? f->label : f->id);

            if (f->type == SETUP_PORTAL_FIELD_CHECKBOX) {
                bool checked = f->default_checked;
                if (rt->storage->load_bool) {
                    (void)rt->storage->load_bool(rt->storage->ctx, f->id, &checked, f->default_checked);
                }
                append(page, PAGE_BUF, &used,
                       "<label class=check><input type=checkbox name=\"%s\" value=1%s>"
                       "<span>%s</span></label>",
                       id_esc, checked ? " checked" : "", label_esc);
            } else if (f->type == SETUP_PORTAL_FIELD_PASSWORD) {
                bool has = false;
                char cur[SETUP_PORTAL_VALUE_MAX + 1] = {0};
                if (rt->storage->load_field) {
                    (void)rt->storage->load_field(rt->storage->ctx, f->id, cur, sizeof(cur), &has);
                }
                memset(cur, 0, sizeof(cur));
                append(page, PAGE_BUF, &used,
                       "<label>%s</label>"
                       "<input name=\"%s\" type=password value=\"\" placeholder=\"%s\" "
                       "autocomplete=new-password>",
                       label_esc, id_esc, has ? "saved — leave blank to keep" : (f->placeholder ? f->placeholder : ""));
            } else {
                char cur[SETUP_PORTAL_VALUE_MAX + 1] = {0};
                bool has = false;
                if (rt->storage->load_field) {
                    (void)rt->storage->load_field(rt->storage->ctx, f->id, cur, sizeof(cur), &has);
                }
                char val_esc[160];
                setup_portal_html_escape(val_esc, sizeof(val_esc), cur);
                const char *ph = f->placeholder ? f->placeholder : "";
                char ph_esc[96];
                setup_portal_html_escape(ph_esc, sizeof(ph_esc), ph);
                append(page, PAGE_BUF, &used,
                       "<label>%s</label>"
                       "<input name=\"%s\" value=\"%s\" placeholder=\"%s\" autocomplete=off>",
                       label_esc, id_esc, val_esc, ph_esc);
            }
        }
    }

#if SETUP_PORTAL_ENABLE_WIFI_SCAN
    append(page, PAGE_BUF, &used,
           "<button class=primary type=submit>Done</button></form>"
           "<p class=hint>Portal: http://" SETUP_AP_IP "</p>"
           "</div><script>"
           "const nets={};"
           "function pollScan(){fetch('/scan').then(r=>r.json()).then(d=>{"
           "const sel=document.getElementById('net');"
           "if(d.scanning)return;"
           "const cur=sel.value;sel.innerHTML='<option value=\"\">-- Select a network --</option>';"
           "Object.keys(nets).forEach(k=>delete nets[k]);"
           "(d.networks||[]).forEach(n=>{nets[n.ssid]=n;"
           "const o=document.createElement('option');o.value=n.ssid;"
           "o.textContent=n.ssid+' ('+n.rssi+'dBm)';sel.appendChild(o);});"
           "if(cur&&nets[cur])sel.value=cur;"
           "}).catch(()=>{});}"
           "document.getElementById('net').onchange=function(){"
           "if(this.value){document.getElementById('ssid').value=this.value;"
           "document.getElementById('wpass').value='';}};"
           "pollScan();setInterval(pollScan,3000);"
           "</script></body></html>");
#else
    append(page, PAGE_BUF, &used,
           "<button class=primary type=submit>Done</button></form>"
           "<p class=hint>Portal: http://" SETUP_AP_IP "</p>"
           "</div></body></html>");
#endif

    httpd_resp_set_type(req, "text/html");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_set_hdr(req, "Link", "<http://" SETUP_AP_IP "/>; rel=\"captive-portal\"");
    httpd_resp_send(req, page, HTTPD_RESP_USE_STRLEN);
    free(page);
    return ESP_OK;
}

static esp_err_t get_root(httpd_req_t *req)
{
    return send_form(req);
}

static esp_err_t get_captive_probe(httpd_req_t *req)
{
    return send_form(req);
}

static esp_err_t get_captive_api(httpd_req_t *req)
{
    httpd_resp_set_type(req, "application/captive+json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_set_hdr(req, "Link", "<http://" SETUP_AP_IP "/>; rel=\"captive-portal\"");
    httpd_resp_sendstr(req, "{\"captive\":true,\"user-portal-url\":\"http://" SETUP_AP_IP "/\"}");
    return ESP_OK;
}

static esp_err_t http_404_handler(httpd_req_t *req, httpd_err_code_t err)
{
    (void)err;
    httpd_resp_set_status(req, "303 See Other");
    httpd_resp_set_hdr(req, "Location", "/");
    httpd_resp_set_type(req, "text/plain");
    httpd_resp_send(req, "Redirect to the captive portal", HTTPD_RESP_USE_STRLEN);
    return ESP_OK;
}

static esp_err_t post_done(httpd_req_t *req)
{
    portal_runtime_t *rt = s_rt;
    if (!rt) {
        return ESP_FAIL;
    }

    int len = req->content_len;
    if (len <= 0 || len > 2048) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "bad form");
        return ESP_FAIL;
    }
    char *body = calloc(1, (size_t)len + 1);
    if (!body) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "oom");
        return ESP_FAIL;
    }
    int got = httpd_req_recv(req, body, len);
    if (got <= 0) {
        free(body);
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "recv");
        return ESP_FAIL;
    }
    body[got] = '\0';

    char ssid[33] = {0};
    char wpass[65] = {0};
    (void)setup_portal_form_get(body, "ssid", ssid, sizeof(ssid));
    bool pass_provided = setup_portal_form_get(body, "wpass", wpass, sizeof(wpass));
    if (pass_provided && wpass[0] == '\0') {
        pass_provided = false; /* empty = keep existing */
    }

    if (!ssid[0]) {
        memset(wpass, 0, sizeof(wpass));
        free(body);
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "SSID is required");
        return ESP_FAIL;
    }

    esp_err_t err = rt->storage->save_wifi(rt->storage->ctx, ssid, wpass, pass_provided);
    memset(wpass, 0, sizeof(wpass));
    if (err != ESP_OK) {
        free(body);
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "save failed");
        return ESP_FAIL;
    }

    if (rt->cfg.fields) {
        for (size_t i = 0; i < rt->cfg.field_count; ++i) {
            const setup_portal_field_t *f = &rt->cfg.fields[i];
            if (!f->visible || !f->id) {
                continue;
            }
            if (f->type == SETUP_PORTAL_FIELD_CHECKBOX) {
                char tmp[8] = {0};
                bool on = setup_portal_form_get(body, f->id, tmp, sizeof(tmp));
                if (rt->storage->save_bool) {
                    (void)rt->storage->save_bool(rt->storage->ctx, f->id, on);
                }
            } else if (f->type == SETUP_PORTAL_FIELD_PASSWORD) {
                char val[SETUP_PORTAL_VALUE_MAX + 1] = {0};
                bool present = setup_portal_form_get(body, f->id, val, sizeof(val));
                if (present && val[0] && rt->storage->save_field) {
                    (void)rt->storage->save_field(rt->storage->ctx, f->id, val);
                }
                memset(val, 0, sizeof(val));
            } else {
                char val[SETUP_PORTAL_VALUE_MAX + 1] = {0};
                if (setup_portal_form_get(body, f->id, val, sizeof(val)) && rt->storage->save_field) {
                    (void)rt->storage->save_field(rt->storage->ctx, f->id, val);
                }
            }
        }
    }
    free(body);

    (void)setup_portal_clear_stay();
    rt->exit_ok = true;
    rt->done = true;

    httpd_resp_set_type(req, "text/html");
    httpd_resp_send(req, "<!DOCTYPE html><html><body><p>Saved. Leaving setup…</p></body></html>",
                    HTTPD_RESP_USE_STRLEN);
    return ESP_OK;
}

static void dhcp_set_captiveportal_url(void)
{
    /* DNS→192.168.4.1 + HTTP captive probes are always on.
     * Optional DHCP option 114 (RFC 8910) when SETUP_PORTAL_DHCP_CAPTIVE_URI_IMPL. */
    esp_netif_t *netif = esp_netif_get_handle_from_ifkey("WIFI_AP_DEF");
    if (!netif) {
        return;
    }
    (void)esp_netif_dhcps_stop(netif);
#if SETUP_PORTAL_DHCP_CAPTIVE_URI_IMPL
    esp_err_t err = esp_netif_dhcps_option(netif, ESP_NETIF_OP_SET, ESP_NETIF_CAPTIVEPORTAL_URI,
                                           (void *)s_captive_uri, strlen(s_captive_uri));
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "DHCP captive portal URI option failed: %s", esp_err_to_name(err));
    } else {
        ESP_LOGI(TAG, "DHCP option 114 captive URI set");
    }
#else
    (void)s_captive_uri;
#endif
    (void)esp_netif_dhcps_start(netif);
}

static void dns_task(void *arg)
{
    portal_runtime_t *rt = arg;
    int sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (sock < 0) {
        vTaskDelete(NULL);
        return;
    }
    struct sockaddr_in addr = {
        .sin_family = AF_INET,
        .sin_port = htons(DNS_PORT),
        .sin_addr.s_addr = htonl(INADDR_ANY),
    };
    if (bind(sock, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        close(sock);
        vTaskDelete(NULL);
        return;
    }

    uint8_t rx[256];
    while (rt && rt->dns_run) {
        struct sockaddr_in from;
        socklen_t fromlen = sizeof(from);
        struct timeval tv = {.tv_sec = 1, .tv_usec = 0};
        setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        int n = recvfrom(sock, rx, sizeof(rx), 0, (struct sockaddr *)&from, &fromlen);
        if (n < 12) {
            continue;
        }
        uint8_t tx[512];
        if ((size_t)n + 16 > sizeof(tx)) {
            continue;
        }
        memcpy(tx, rx, (size_t)n);
        tx[2] = 0x81;
        tx[3] = 0x80;
        int qend = 12;
        while (qend < n && rx[qend] != 0) {
            qend += 1 + rx[qend];
        }
        qend += 5;
        if (qend > n || qend < 16) {
            continue;
        }
        uint16_t qtype = ((uint16_t)rx[qend - 4] << 8) | rx[qend - 3];
        if (qtype != 1) {
            tx[6] = 0;
            tx[7] = 0;
            (void)sendto(sock, tx, (size_t)n, 0, (struct sockaddr *)&from, fromlen);
            continue;
        }
        tx[6] = 0;
        tx[7] = 1;
        int o = n;
        tx[o++] = 0xc0;
        tx[o++] = 0x0c;
        tx[o++] = 0x00;
        tx[o++] = 0x01;
        tx[o++] = 0x00;
        tx[o++] = 0x01;
        tx[o++] = 0x00;
        tx[o++] = 0x00;
        tx[o++] = 0x00;
        tx[o++] = 0x1e;
        tx[o++] = 0x00;
        tx[o++] = 0x04;
        tx[o++] = 192;
        tx[o++] = 168;
        tx[o++] = 4;
        tx[o++] = 1;
        (void)sendto(sock, tx, (size_t)o, 0, (struct sockaddr *)&from, fromlen);
    }
    close(sock);
    vTaskDelete(NULL);
}

static void ap_event_handler(void *arg, esp_event_base_t event_base, int32_t event_id, void *event_data)
{
    portal_runtime_t *rt = arg;
    if (!rt || event_base != WIFI_EVENT) {
        return;
    }
    if (event_id == WIFI_EVENT_AP_STACONNECTED) {
        rt->ap_clients++;
        ESP_LOGI(TAG, "Station joined SoftAP (clients=%d)", rt->ap_clients);
    } else if (event_id == WIFI_EVENT_AP_STADISCONNECTED) {
        if (rt->ap_clients > 0) {
            rt->ap_clients--;
        }
        ESP_LOGI(TAG, "Station left SoftAP (clients=%d)", rt->ap_clients);
    }
}

static bool try_saved_wifi(portal_runtime_t *rt)
{
    char ssid[33] = {0};
    char pass[65] = {0};
    bool has_pass = false;
    if (!rt->storage->load_wifi ||
        rt->storage->load_wifi(rt->storage->ctx, ssid, sizeof(ssid), &has_pass) != ESP_OK || !ssid[0]) {
        ESP_LOGI(TAG, "Timeout probe: no saved SSID");
        return false;
    }
    if (rt->storage->get_wifi_password) {
        (void)rt->storage->get_wifi_password(rt->storage->ctx, pass, sizeof(pass));
    }

    ESP_LOGI(TAG, "Timeout probe: trying saved SSID");
    wifi_config_t sta = {0};
    strncpy((char *)sta.sta.ssid, ssid, sizeof(sta.sta.ssid) - 1);
    strncpy((char *)sta.sta.password, pass, sizeof(sta.sta.password) - 1);
    memset(pass, 0, sizeof(pass));

    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &sta));
    ESP_ERROR_CHECK(esp_wifi_connect());

    const uint32_t deadline = now_ms() + 15000;
    while (now_ms() < deadline) {
        wifi_ap_record_t ap_info;
        if (esp_wifi_sta_get_ap_info(&ap_info) == ESP_OK) {
            esp_netif_t *sta_netif = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
            if (sta_netif) {
                esp_netif_ip_info_t ip;
                if (esp_netif_get_ip_info(sta_netif, &ip) == ESP_OK && ip.ip.addr != 0) {
                    ESP_LOGI(TAG, "Timeout probe: got IP");
                    (void)esp_wifi_disconnect();
                    return true;
                }
            }
        }
        vTaskDelay(pdMS_TO_TICKS(200));
    }
    (void)esp_wifi_disconnect();
    ESP_LOGI(TAG, "Timeout probe: no IP — keeping portal open");
    return false;
}

static void harden_ap_protocol(void)
{
    /* Prefer legacy 11bgn SoftAP — 11ax SoftAP breaks some phone captive UIs on C6. */
    uint8_t proto = WIFI_PROTOCOL_11B | WIFI_PROTOCOL_11G | WIFI_PROTOCOL_11N;
    (void)esp_wifi_set_protocol(WIFI_IF_AP, proto);
    (void)esp_wifi_set_max_tx_power(40);
}

esp_err_t setup_portal_run(const setup_portal_config_t *cfg_in)
{
    if (!cfg_in) {
        return ESP_ERR_INVALID_ARG;
    }

    portal_runtime_t *rt = calloc(1, sizeof(*rt));
    if (!rt) {
        return ESP_ERR_NO_MEM;
    }
    rt->cfg = *cfg_in;
    if (!rt->cfg.storage) {
        rt->cfg.storage = setup_portal_storage_nvs_get();
    }
    rt->storage = rt->cfg.storage;
    if (!rt->cfg.ap_ssid_prefix) {
        rt->cfg.ap_ssid_prefix = SETUP_PORTAL_DEFAULT_AP_PREFIX;
    }
    if (!rt->cfg.app_name) {
        rt->cfg.app_name = "Device";
    }

    s_rt = rt;
#if SETUP_PORTAL_ENABLE_WIFI_SCAN
    rt->scan_mu = xSemaphoreCreateMutex();
    snprintf(rt->scan_json, sizeof(rt->scan_json), "{\"scanning\":true,\"networks\":[]}");
#endif
    setup_portal_timeout_init(&rt->timeout, rt->cfg.timeout_ms, now_ms());

    build_ap_ssid(rt->ap_ssid, sizeof(rt->ap_ssid), rt->cfg.ap_ssid_prefix);
    ESP_LOGW(TAG, "Opening SoftAP \"%s\" — http://%s (timeout_ms=%u)", rt->ap_ssid, SETUP_AP_IP,
             (unsigned)rt->cfg.timeout_ms);

    ESP_ERROR_CHECK(esp_netif_init());
    esp_err_t loop_err = esp_event_loop_create_default();
    if (loop_err != ESP_OK && loop_err != ESP_ERR_INVALID_STATE) {
        ESP_ERROR_CHECK(loop_err);
    }
    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, &ap_event_handler, rt));

    if (!esp_netif_get_handle_from_ifkey("WIFI_AP_DEF")) {
        esp_netif_create_default_wifi_ap();
    }
    if (!esp_netif_get_handle_from_ifkey("WIFI_STA_DEF")) {
        esp_netif_create_default_wifi_sta();
    }
    dhcp_set_captiveportal_url();

    wifi_init_config_t wifi_cfg = WIFI_INIT_CONFIG_DEFAULT();
    esp_err_t werr = esp_wifi_init(&wifi_cfg);
    if (werr != ESP_OK && werr != ESP_ERR_INVALID_STATE) {
        ESP_ERROR_CHECK(werr);
    }

    wifi_config_t ap = {0};
    strncpy((char *)ap.ap.ssid, rt->ap_ssid, sizeof(ap.ap.ssid) - 1);
    ap.ap.ssid_len = (uint8_t)strlen((char *)ap.ap.ssid);
    ap.ap.channel = 6;
    ap.ap.max_connection = 4;
    if (rt->cfg.ap_password && rt->cfg.ap_password[0]) {
        strncpy((char *)ap.ap.password, rt->cfg.ap_password, sizeof(ap.ap.password) - 1);
        ap.ap.authmode = WIFI_AUTH_WPA2_PSK;
    } else {
        ap.ap.authmode = WIFI_AUTH_OPEN;
    }

    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_APSTA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &ap));

    rt->dns_run = true;
    (void)xTaskCreate(dns_task, "setup_dns", 3072, rt, 3, NULL);

    esp_log_level_set("httpd_uri", ESP_LOG_ERROR);
    esp_log_level_set("httpd_txrx", ESP_LOG_ERROR);
    esp_log_level_set("httpd_parse", ESP_LOG_ERROR);

    httpd_config_t http = HTTPD_DEFAULT_CONFIG();
    http.max_uri_handlers = 20;
    http.stack_size = 8192;
    http.lru_purge_enable = true;
    http.uri_match_fn = httpd_uri_match_wildcard;
    ESP_ERROR_CHECK(httpd_start(&rt->httpd, &http));

    const httpd_uri_t uris[] = {
        {.uri = "/", .method = HTTP_GET, .handler = get_root},
#if SETUP_PORTAL_ENABLE_WIFI_SCAN
        {.uri = "/scan", .method = HTTP_GET, .handler = get_scan},
#endif
        {.uri = "/done", .method = HTTP_POST, .handler = post_done},
        {.uri = "/.well-known/captive-portal", .method = HTTP_GET, .handler = get_captive_api},
        {.uri = "/generate_204", .method = HTTP_GET, .handler = get_captive_probe},
        {.uri = "/gen_204", .method = HTTP_GET, .handler = get_captive_probe},
        {.uri = "/hotspot-detect.html", .method = HTTP_GET, .handler = get_captive_probe},
        {.uri = "/library/test/success.html", .method = HTTP_GET, .handler = get_captive_probe},
        {.uri = "/connecttest.txt", .method = HTTP_GET, .handler = get_captive_probe},
        {.uri = "/ncsi.txt", .method = HTTP_GET, .handler = get_captive_probe},
        {.uri = "/canonical.html", .method = HTTP_GET, .handler = get_captive_probe},
        {.uri = "/success.txt", .method = HTTP_GET, .handler = get_captive_probe},
        {.uri = "/*", .method = HTTP_GET, .handler = get_captive_probe},
    };
    for (size_t i = 0; i < sizeof(uris) / sizeof(uris[0]); ++i) {
        ESP_ERROR_CHECK(httpd_register_uri_handler(rt->httpd, &uris[i]));
    }
    ESP_ERROR_CHECK(httpd_register_err_handler(rt->httpd, HTTPD_404_NOT_FOUND, http_404_handler));

    ESP_ERROR_CHECK(esp_wifi_start());
    harden_ap_protocol();
    ESP_ERROR_CHECK(esp_wifi_stop());
    ESP_ERROR_CHECK(esp_wifi_start());
    harden_ap_protocol();

#if SETUP_PORTAL_ENABLE_WIFI_SCAN
    (void)xTaskCreate(scan_task, "wifi_scan", 4096, rt, 3, NULL);
#endif

    while (!rt->done) {
        if (setup_portal_timeout_tick(&rt->timeout, now_ms(), ap_has_clients())) {
            ESP_LOGI(TAG, "Idle timeout — probing saved Wi-Fi");
            if (try_saved_wifi(rt)) {
                (void)setup_portal_clear_stay();
                rt->exit_ok = true;
                rt->done = true;
                break;
            }
            /* Re-arm idle window; keep portal open. */
            setup_portal_timeout_init(&rt->timeout, rt->cfg.timeout_ms, now_ms());
            ESP_LOGI(TAG, "Saved Wi-Fi unavailable — portal stays open");
        }
        vTaskDelay(pdMS_TO_TICKS(250));
    }

    rt->dns_run = false;
    if (rt->httpd) {
        httpd_stop(rt->httpd);
        rt->httpd = NULL;
    }
    (void)esp_event_handler_unregister(WIFI_EVENT, ESP_EVENT_ANY_ID, &ap_event_handler);

    bool restart = rt->cfg.restart_on_done && rt->exit_ok;
    s_rt = NULL;
#if SETUP_PORTAL_ENABLE_WIFI_SCAN
    if (rt->scan_mu) {
        vSemaphoreDelete(rt->scan_mu);
    }
#endif
    free(rt);

    if (restart) {
        vTaskDelay(pdMS_TO_TICKS(500));
        esp_restart();
    }
    return ESP_OK;
}
