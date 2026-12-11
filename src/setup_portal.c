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
    volatile bool scan_request; /* multi page "Refresh Networks" */
    volatile bool scan_task_running;
#endif
    char ap_ssid[33];
} portal_runtime_t;

static portal_runtime_t *s_rt;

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
        rt->scan_request = false;
        if (esp_wifi_scan_start(&cfg, true) == ESP_OK) {
            if (rt->scan_mu && xSemaphoreTake(rt->scan_mu, pdMS_TO_TICKS(2000)) == pdTRUE) {
                rebuild_scan_json(rt);
                xSemaphoreGive(rt->scan_mu);
            }
        }
#if SETUP_PORTAL_ENABLE_MULTI_NETWORK
        else if (rt->scan_mu && xSemaphoreTake(rt->scan_mu, pdMS_TO_TICKS(2000)) == pdTRUE) {
            /* Report "not scanning" with whatever list we had (Web3E: scan failed). */
            if (!rt->scan_ready) {
                snprintf(rt->scan_json, sizeof(rt->scan_json), "{\"scanning\":false,\"networks\":[]}");
            }
            rt->scan_ready = true;
            xSemaphoreGive(rt->scan_mu);
        }
        /* Web3E picker: one scan at start, then only on Refresh (rescanning hops
         * the SoftAP channel and disturbs the phone). */
        while (rt && !rt->done && !rt->scan_request) {
            vTaskDelay(pdMS_TO_TICKS(200));
        }
#else
        for (int i = 0; i < 60 && rt && !rt->done; ++i) {
            vTaskDelay(pdMS_TO_TICKS(200)); /* 12 s between scans, exits promptly on Done */
        }
#endif
    }
    rt->scan_task_running = false; /* run() waits for this before freeing rt */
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

static void save_fields_from_body(portal_runtime_t *rt, const char *body);
static void save_options_from_body(portal_runtime_t *rt, const char *body);

/* ---- Firmware-supplied option checkboxes (one stored byte, bit i = option i) ---- */

static size_t option_count(const portal_runtime_t *rt)
{
    if (!rt->cfg.options) {
        return 0;
    }
    return rt->cfg.option_count > SETUP_PORTAL_MAX_OPTIONS ? SETUP_PORTAL_MAX_OPTIONS : rt->cfg.option_count;
}

static void option_form_name(unsigned i, char *out, size_t out_sz)
{
    snprintf(out, out_sz, "opt%u", i);
}

static void load_stored_options(portal_runtime_t *rt, uint8_t *bits, bool *valid)
{
    *bits = 0;
    *valid = false;
    if (rt->storage->load_options) {
        (void)rt->storage->load_options(rt->storage->ctx, bits, valid);
    }
}

static bool fields_visible(const portal_runtime_t *rt)
{
    if (rt->cfg.fields) {
        for (size_t i = 0; i < rt->cfg.field_count; ++i) {
            if (rt->cfg.fields[i].visible && rt->cfg.fields[i].id) {
                return true;
            }
        }
    }
    return false;
}

static void render_options(portal_runtime_t *rt, char *page, size_t buf_sz, int *used, bool heading_done)
{
    size_t n = option_count(rt);
    if (n == 0) {
        return;
    }
    if (!heading_done) {
        append(page, buf_sz, used, "<h2>Options</h2>");
    }
    uint8_t stored = 0;
    bool valid = false;
    load_stored_options(rt, &stored, &valid);
    uint8_t bits = setup_portal_options_resolve(rt->cfg.options, n, stored, valid);
    for (size_t i = 0; i < n; ++i) {
        char name[8];
        char label_esc[SETUP_PORTAL_FIELD_LABEL_MAX * 6 + 1];
        option_form_name((unsigned)i, name, sizeof(name));
        setup_portal_html_escape(label_esc, sizeof(label_esc),
                                 rt->cfg.options[i].label ? rt->cfg.options[i].label : "");
        bool checked = (bits & setup_portal_option_mask((unsigned)i)) != 0;
        append(page, buf_sz, used,
               "<label class=check><input type=checkbox name=\"%s\" value=1%s>"
               "<span>%s</span></label>",
               name, checked ? " checked" : "", label_esc);
    }
}

static void render_fields(portal_runtime_t *rt, char *page, size_t buf_sz, int *used)
{
    bool any = fields_visible(rt);
    if (rt->cfg.fields && rt->cfg.field_count) {
        if (any) {
            append(page, buf_sz, used, "<h2>Options</h2>");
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
                append(page, buf_sz, used,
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
                append(page, buf_sz, used,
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
                append(page, buf_sz, used,
                       "<label>%s</label>"
                       "<input name=\"%s\" value=\"%s\" placeholder=\"%s\" autocomplete=off>",
                       label_esc, id_esc, val_esc, ph_esc);
            }
        }
    }
    render_options(rt, page, buf_sz, used, any);
}

#if !SETUP_PORTAL_ENABLE_MULTI_NETWORK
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

    render_fields(rt, page, PAGE_BUF, &used);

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
#endif /* !SETUP_PORTAL_ENABLE_MULTI_NETWORK */

#if SETUP_PORTAL_ENABLE_MULTI_NETWORK
/* ---------------------------------------------------------------------------
 * Multi-network picker — same abilities as the Web3E 1.48 CaptivePortal page
 * (src/portal/CaptivePortal.cpp handleRoot/handleScan/handleRefresh/handleSave/
 * handleList/handleRemove/handleDone). Saved entries render SSID only; no
 * password (or its length) ever leaves the device. SSIDs are HTML-escaped
 * server side and inserted with textContent client side.
 * ------------------------------------------------------------------------- */

static const char s_multi_css[] =
    "<style>"
    "body{font-family:Arial,sans-serif;margin:20px;background:#f5f5f5}"
    ".container{max-width:600px;margin:0 auto;background:#fff;padding:20px;border-radius:8px;"
    "box-shadow:0 2px 4px rgba(0,0,0,.1)}"
    "h1{color:#333;margin-top:0;margin-bottom:5px}"
    ".subtitle{color:#666;font-size:14px;margin-top:0;margin-bottom:20px}"
    "h2{color:#666;font-size:18px;margin-top:30px;border-bottom:2px solid #ddd;padding-bottom:5px}"
    "button{background:#007bff;color:#fff;border:none;padding:10px 20px;border-radius:4px;cursor:pointer;"
    "font-size:14px;margin:5px}"
    "button:hover{background:#0056b3}button.danger{background:#dc3545}button.success{background:#28a745}"
    "input,select{width:100%;padding:10px;margin:5px 0;border:1px solid #ddd;border-radius:4px;"
    "box-sizing:border-box}"
    ".pwd-wrapper{position:relative;display:block;margin-bottom:10px}"
    ".pwd-wrapper input{width:100%;padding-right:60px}"
    ".pwd-toggle{position:absolute;right:5px;top:50%;transform:translateY(-50%);background:#6c757d;"
    "color:#fff;border:none;padding:5px 10px;border-radius:3px;cursor:pointer;font-size:12px;margin:0}"
    "label{display:block;margin-top:10px;color:#555;font-weight:bold}"
    "label.check{display:flex;align-items:flex-start;gap:.55rem;margin:1rem 0;font-weight:400}"
    "label.check input{width:auto;margin-top:.2rem}"
    ".saved-item{padding:10px;margin:5px 0;background:#fff3cd;border-radius:4px;display:flex;"
    "justify-content:space-between;align-items:center;word-break:break-all}.saved-item button{flex-shrink:0}"
    ".status{padding:10px;margin:10px 0;border-radius:4px;display:none}"
    ".status.success{background:#d4edda;color:#155724;display:block}"
    ".status.error{background:#f8d7da;color:#721c24;display:block}"
    ".status.info{background:#d1ecf1;color:#0c5460;display:block}"
    ".hidden{display:none}"
    ".device-info{background:#e7f3ff;padding:10px;border-radius:4px;margin-bottom:20px;font-size:12px;"
    "color:#004085;word-break:break-all}"
    ".scanning{color:#6c757d;font-style:italic;font-size:14px;font-weight:normal}"
    "</style></head><body><div class=\"container\">";

#if SETUP_PORTAL_ENABLE_WIFI_SCAN
static const char s_multi_scan_html[] =
    "<h2>Select Network</h2>"
    "<label>Available Networks <span id=\"scan-status\" class=\"scanning\">Scanning...</span></label>"
    "<select id=\"network-select\" onchange=\"onNetworkSelected()\">"
    "<option value=\"\">-- Select a network --</option></select>"
    "<button type=\"button\" onclick=\"refreshNetworks()\" style=\"margin-top:8px\">Refresh Networks</button>"
    "<div id=\"network-pwd-section\" class=\"hidden\">"
    "<label>Password</label>"
    "<div class=\"pwd-wrapper\"><input type=\"password\" id=\"network-password\" placeholder=\"Enter password\" "
    "autocomplete=\"new-password\">"
    "<button class=\"pwd-toggle\" type=\"button\" onclick=\"togglePassword('network-password',this)\">show</button>"
    "</div>"
    "<button type=\"button\" onclick=\"addSelectedNetwork()\">Add Network</button></div>";
#endif

static const char s_multi_hidden_html[] =
    "<h2>Add Hidden Network</h2>"
    "<label>SSID</label><input type=\"text\" id=\"hidden-ssid\" placeholder=\"Network name\" maxlength=\"32\" "
    "autocomplete=\"off\">"
    "<label>Password</label>"
    "<div class=\"pwd-wrapper\"><input type=\"password\" id=\"hidden-password\" placeholder=\"Leave empty for open\" "
    "maxlength=\"64\" autocomplete=\"new-password\">"
    "<button class=\"pwd-toggle\" type=\"button\" onclick=\"togglePassword('hidden-password',this)\">show</button>"
    "</div>"
    "<button type=\"button\" onclick=\"addHiddenNetwork()\">Add to List</button>"
    "<h2>Saved Networks</h2><div id=\"saved-networks\" class=\"network-list\"></div>"
    "<p class=\"subtitle\" style=\"margin-top:6px\">Re-adding a saved network with a blank password keeps "
    "its saved password.</p>";

static const char s_multi_tail_html[] =
    "<button id=\"done-btn\" class=\"success\" type=\"button\" onclick=\"commitAndReboot()\" "
    "style=\"width:100%;margin:20px 0 0 0;font-size:16px\">Done - Save &amp; Reboot</button>"
    "</div><script>"
    "let networksBySsid={};let selectFocused=false;let scanPollInterval=null;"
    "function $(i){return document.getElementById(i);}"
    "function showStatus(msg,type){const s=$('status');s.textContent=msg;"
    "s.className='status '+(type||'success');setTimeout(()=>{s.className='status'},5000);}"
    "function togglePassword(id,b){const i=$(id);const h=i.type==='password';i.type=h?'text':'password';"
    "if(b)b.textContent=h?'hide':'show';}"
    "function post(url,body){return fetch(url,{method:'POST',headers:{'Content-Type':"
    "'application/x-www-form-urlencoded'},body:body||''}).then(r=>r.text().then(t=>({ok:r.ok,t:t})));}"
    "function enc(k,v){return k+'='+encodeURIComponent(v);}"
#if SETUP_PORTAL_ENABLE_WIFI_SCAN
    "$('network-select').addEventListener('focus',()=>selectFocused=true);"
    "$('network-select').addEventListener('blur',()=>selectFocused=false);"
    "function applyNetworkList(data){const status=$('scan-status');const sel=$('network-select');"
    "if(data.scanning){status.textContent='Scanning...';return;}status.textContent='';"
    "if(!data.networks){return;}const cur=sel.value;networksBySsid={};"
    "while(sel.options.length>1)sel.remove(1);"
    "data.networks.forEach(net=>{networksBySsid[net.ssid]=net;"
    "const signal=net.rssi>-50?'****':(net.rssi>-70?'***':'**');"
    "const opt=document.createElement('option');opt.value=net.ssid;"
    "opt.textContent=net.ssid+' '+signal+(net.encrypted?' [locked]':'');sel.appendChild(opt);});"
    "if(cur&&networksBySsid[cur])sel.value=cur;"
    "if(data.networks.length===0){status.textContent='No networks \\u2014 tap Refresh';}}"
    "function pollNetworks(){if(selectFocused)return;fetch('/scan').then(r=>r.json()).then(data=>{"
    "applyNetworkList(data);"
    "if(!data.scanning&&scanPollInterval){clearInterval(scanPollInterval);scanPollInterval=null;}"
    "}).catch(()=>{});}"
    "function refreshNetworks(){$('scan-status').textContent='Scanning...';"
    "fetch('/refresh',{method:'POST'}).then(r=>r.json()).then(()=>{"
    "if(!scanPollInterval){scanPollInterval=setInterval(pollNetworks,1000);}"
    "setTimeout(pollNetworks,300);}).catch(()=>showStatus('Refresh failed','error'));}"
    "function onNetworkSelected(){const sel=$('network-select');const sec=$('network-pwd-section');"
    "if(!sel.value){sec.classList.add('hidden');return;}sec.classList.remove('hidden');"
    "const net=networksBySsid[sel.value];$('network-password').value='';"
    "$('network-password').placeholder=(net&&!net.encrypted)?'(open network)':"
    "(savedSsids[sel.value]?'saved \\u2014 leave blank to keep':'Enter password');}"
    "function addSelectedNetwork(){const ssid=$('network-select').value;"
    "const password=$('network-password').value;if(!ssid)return;"
    "post('/save',enc('ssid',ssid)+'&'+enc('password',password)).then(x=>{"
    "$('network-password').value='';showStatus(x.t,x.ok?'success':'error');loadSavedNetworks();})"
    ".catch(()=>showStatus('Save failed','error'));}"
#endif
    "let savedSsids={};"
    "function addHiddenNetwork(){const ssid=$('hidden-ssid').value;"
    "const password=$('hidden-password').value;if(!ssid)return;"
    "post('/save',enc('ssid',ssid)+'&'+enc('password',password)).then(x=>{"
    "showStatus(x.t,x.ok?'success':'error');if(x.ok){$('hidden-ssid').value='';}"
    "$('hidden-password').value='';loadSavedNetworks();})"
    ".catch(()=>showStatus('Save failed','error'));}"
    "function loadSavedNetworks(){fetch('/list').then(r=>r.json()).then(data=>{"
    "const div=$('saved-networks');div.textContent='';savedSsids={};"
    "if(!data.length){const p=document.createElement('p');p.textContent='No networks saved yet.';"
    "div.appendChild(p);return;}"
    "data.forEach((net,idx)=>{savedSsids[net.ssid]=1;const item=document.createElement('div');"
    "item.className='saved-item';const sp=document.createElement('span');"
    "sp.textContent=net.ssid+(net.open?' (open)':'');"
    "const b=document.createElement('button');b.className='danger';b.type='button';b.textContent='Remove';"
    "b.onclick=()=>removeNetwork(idx);item.appendChild(sp);item.appendChild(b);div.appendChild(item);});"
    "}).catch(()=>{});}"
    "function removeNetwork(idx){post('/remove','index='+idx).then(x=>{"
    "showStatus(x.t,x.ok?'success':'error');loadSavedNetworks();});}"
    "function commitAndReboot(){const btn=$('done-btn');btn.disabled=true;btn.textContent='Saving...';"
    "const f=$('opts');const body=f?new URLSearchParams(new FormData(f)).toString():'';"
    "post('/done',body).then(x=>{if(!x.ok){showStatus(x.t,'error');btn.disabled=false;"
    "btn.textContent='Done - Save & Reboot';return;}showStatus(x.t,'info');btn.textContent='Rebooting...';"
    "}).catch(()=>{showStatus('Failed','error');btn.disabled=false;btn.textContent='Done - Save & Reboot';});}"
#if SETUP_PORTAL_ENABLE_WIFI_SCAN
    "pollNetworks();scanPollInterval=setInterval(pollNetworks,1000);"
    "setTimeout(()=>{if(scanPollInterval){clearInterval(scanPollInterval);scanPollInterval=null;}},20000);"
#endif
    "loadSavedNetworks();"
    "</script></body></html>";

static setup_portal_reason_t multi_reason(const portal_runtime_t *rt)
{
    return rt->cfg.reason != SETUP_PORTAL_REASON_NONE ? rt->cfg.reason : setup_portal_get_reason();
}

static esp_err_t send_multi_page(httpd_req_t *req)
{
    portal_runtime_t *rt = s_rt;
    if (!rt) {
        return ESP_FAIL;
    }
    const size_t dyn_sz = 8192;
    char *page = malloc(dyn_sz);
    if (!page) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "oom");
        return ESP_FAIL;
    }
    const char *app = rt->cfg.app_name ? rt->cfg.app_name : "Device";
    char app_esc[64];
    setup_portal_html_escape(app_esc, sizeof(app_esc), app);
    const char *sub = rt->cfg.subtitle ? rt->cfg.subtitle : "Offline Wi-Fi reconfiguration";
    char sub_esc[160];
    setup_portal_html_escape(sub_esc, sizeof(sub_esc), sub);
    char addr_esc[112];
    if (rt->cfg.device_address && rt->cfg.device_address[0]) {
        setup_portal_html_escape(addr_esc, sizeof(addr_esc), rt->cfg.device_address);
    } else {
        snprintf(addr_esc, sizeof(addr_esc), "(unavailable)");
    }

    httpd_resp_set_type(req, "text/html");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_set_hdr(req, "Link", "<http://" SETUP_AP_IP "/>; rel=\"captive-portal\"");

    int used = 0;
    append(page, dyn_sz, &used,
           "<!DOCTYPE html><html><head><meta charset=\"UTF-8\">"
           "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">"
           "<title>%s Setup</title>",
           app_esc);
    httpd_resp_send_chunk(req, page, used);
    httpd_resp_send_chunk(req, s_multi_css, HTTPD_RESP_USE_STRLEN);

    used = 0;
    append(page, dyn_sz, &used,
           "<h1>%s Setup</h1><p class=\"subtitle\">%s</p>"
           "<div class=\"device-info\"><strong>Device Address:</strong> %s</div>",
           app_esc, sub_esc, addr_esc);
    switch (multi_reason(rt)) {
    case SETUP_PORTAL_REASON_LOST_WIFI:
        append(page, dyn_sz, &used,
               "<div class=\"status info\" style=\"display:block\">Portal opened: saved Wi-Fi networks not "
               "visible. Add network(s) and tap Done to reconnect.</div>");
        break;
    case SETUP_PORTAL_REASON_REVOKE:
        append(page, dyn_sz, &used,
               "<div class=\"status info\" style=\"display:block\">Setup portal opened by request. "
               "Saved Wi-Fi is kept \xE2\x80\x94 review and tap Done to reconnect and resume normal "
               "operation.</div>");
        break;
    default:
        append(page, dyn_sz, &used,
               "<div class=\"status info\" style=\"display:block\">Setup portal held open "
               "(triple power-cycle). Saved Wi-Fi is kept \xE2\x80\x94 review and tap Done to "
               "reconnect and resume normal operation.</div>");
        break;
    }
    append(page, dyn_sz, &used, "<div id=\"status\" class=\"status\"></div>");
    httpd_resp_send_chunk(req, page, used);

#if SETUP_PORTAL_ENABLE_WIFI_SCAN
    httpd_resp_send_chunk(req, s_multi_scan_html, HTTPD_RESP_USE_STRLEN);
#endif
    httpd_resp_send_chunk(req, s_multi_hidden_html, HTTPD_RESP_USE_STRLEN);

    used = 0;
    append(page, dyn_sz, &used, "<form id=\"opts\" onsubmit=\"return false\">");
    render_fields(rt, page, dyn_sz, &used);
    append(page, dyn_sz, &used, "</form>");
    httpd_resp_send_chunk(req, page, used);
    memset(page, 0, dyn_sz);
    free(page);

    httpd_resp_send_chunk(req, s_multi_tail_html, HTTPD_RESP_USE_STRLEN);
    return httpd_resp_send_chunk(req, NULL, 0);
}

/* Read a small urlencoded body. Empty body allowed. Caller frees *out. */
static esp_err_t read_body(httpd_req_t *req, char **out, size_t max_len)
{
    *out = NULL;
    int len = req->content_len;
    if (len < 0 || (size_t)len > max_len) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "bad form");
        return ESP_FAIL;
    }
    char *body = calloc(1, (size_t)len + 1);
    if (!body) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "oom");
        return ESP_FAIL;
    }
    int got = 0;
    while (got < len) {
        int r = httpd_req_recv(req, body + got, len - got);
        if (r == HTTPD_SOCK_ERR_TIMEOUT) {
            continue;
        }
        if (r <= 0) {
            free(body);
            httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "recv");
            return ESP_FAIL;
        }
        got += r;
    }
    body[got] = '\0';
    *out = body;
    return ESP_OK;
}

static void send_text(httpd_req_t *req, const char *status, const char *text)
{
    if (status) {
        httpd_resp_set_status(req, status);
    }
    httpd_resp_set_type(req, "text/plain");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_sendstr(req, text);
}

static int multi_load(portal_runtime_t *rt, setup_portal_wifi_cred_t *list)
{
    int n = 0;
    if (!rt->storage->load_networks ||
        rt->storage->load_networks(rt->storage->ctx, list, SETUP_PORTAL_MAX_NETWORKS, &n) != ESP_OK) {
        return 0;
    }
    return n;
}

static esp_err_t post_save_network(httpd_req_t *req)
{
    portal_runtime_t *rt = s_rt;
    if (!rt) {
        return ESP_FAIL;
    }
    char *body = NULL;
    if (read_body(req, &body, 512) != ESP_OK) {
        return ESP_FAIL;
    }
    char ssid[SETUP_PORTAL_SSID_MAX + 2] = {0};
    char pass[SETUP_PORTAL_PASSWORD_MAX + 2] = {0};
    bool has_ssid = setup_portal_form_get(body, "ssid", ssid, sizeof(ssid));
    (void)setup_portal_form_get(body, "password", pass, sizeof(pass));
    memset(body, 0, strlen(body));
    free(body);
    if (!has_ssid || !ssid[0]) {
        memset(pass, 0, sizeof(pass));
        send_text(req, "400 Bad Request", "Missing SSID");
        return ESP_OK;
    }
    if (strlen(ssid) > SETUP_PORTAL_SSID_MAX || strlen(pass) > SETUP_PORTAL_PASSWORD_MAX) {
        memset(pass, 0, sizeof(pass));
        send_text(req, "400 Bad Request", "SSID max 32 / password max 64 characters");
        return ESP_OK;
    }

    setup_portal_wifi_cred_t list[SETUP_PORTAL_MAX_NETWORKS];
    memset(list, 0, sizeof(list));
    int n = multi_load(rt, list);
    int nn = setup_portal_wifi_list_upsert(list, n, SETUP_PORTAL_MAX_NETWORKS, ssid, pass, pass[0] != '\0');
    memset(pass, 0, sizeof(pass));
    esp_err_t err = ESP_FAIL;
    if (nn >= 0 && rt->storage->save_networks) {
        err = rt->storage->save_networks(rt->storage->ctx, list, nn);
    }
    memset(list, 0, sizeof(list));
    if (err != ESP_OK) {
        send_text(req, "500 Internal Server Error",
                  nn < 0 ? "Failed to add network (list full)" : "Failed to add network");
        return ESP_OK;
    }
    char msg[64];
    snprintf(msg, sizeof(msg), "Saved %s", ssid); /* text/plain; page uses textContent */
    send_text(req, NULL, msg);
    return ESP_OK;
}

static esp_err_t get_list(httpd_req_t *req)
{
    portal_runtime_t *rt = s_rt;
    if (!rt) {
        return ESP_FAIL;
    }
    setup_portal_wifi_cred_t list[SETUP_PORTAL_MAX_NETWORKS];
    memset(list, 0, sizeof(list));
    int n = multi_load(rt, list);
    char json[SETUP_PORTAL_MAX_NETWORKS * 96 + 8];
    int used = 0;
    append(json, sizeof(json), &used, "[");
    for (int i = 0; i < n; ++i) {
        char esc[80];
        setup_portal_json_escape(esc, sizeof(esc), list[i].ssid);
        append(json, sizeof(json), &used, "%s{\"ssid\":\"%s\",\"open\":%s}", i ? "," : "", esc,
               list[i].pw_len ? "false" : "true");
    }
    append(json, sizeof(json), &used, "]");
    memset(list, 0, sizeof(list));
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_sendstr(req, json);
    return ESP_OK;
}

static esp_err_t post_remove_network(httpd_req_t *req)
{
    portal_runtime_t *rt = s_rt;
    if (!rt) {
        return ESP_FAIL;
    }
    char *body = NULL;
    if (read_body(req, &body, 64) != ESP_OK) {
        return ESP_FAIL;
    }
    char idx_s[8] = {0};
    bool has = setup_portal_form_get(body, "index", idx_s, sizeof(idx_s));
    free(body);
    if (!has || !idx_s[0]) {
        send_text(req, "400 Bad Request", "Missing index");
        return ESP_OK;
    }
    int idx = atoi(idx_s);
    setup_portal_wifi_cred_t list[SETUP_PORTAL_MAX_NETWORKS];
    memset(list, 0, sizeof(list));
    int n = multi_load(rt, list);
    int nn = setup_portal_wifi_list_remove(list, n, idx);
    esp_err_t err = ESP_FAIL;
    if (nn >= 0 && rt->storage->save_networks) {
        err = rt->storage->save_networks(rt->storage->ctx, list, nn);
    }
    memset(list, 0, sizeof(list));
    if (err != ESP_OK) {
        send_text(req, "500 Internal Server Error", "Failed to remove network");
    } else {
        send_text(req, NULL, "Network removed");
    }
    return ESP_OK;
}

#if SETUP_PORTAL_ENABLE_WIFI_SCAN
static esp_err_t post_refresh(httpd_req_t *req)
{
    portal_runtime_t *rt = s_rt;
    if (!rt) {
        return ESP_FAIL;
    }
    if (rt->scan_mu && xSemaphoreTake(rt->scan_mu, pdMS_TO_TICKS(500)) == pdTRUE) {
        rt->scan_ready = false; /* /scan reports scanning:true until the new scan lands */
        xSemaphoreGive(rt->scan_mu);
    }
    rt->scan_request = true;
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_sendstr(req, "{\"ok\":true,\"scanning\":true}");
    return ESP_OK;
}
#endif

static esp_err_t post_done_multi(httpd_req_t *req)
{
    portal_runtime_t *rt = s_rt;
    if (!rt) {
        return ESP_FAIL;
    }
    char *body = NULL;
    if (read_body(req, &body, 2048) != ESP_OK) {
        return ESP_FAIL;
    }
    setup_portal_wifi_cred_t list[SETUP_PORTAL_MAX_NETWORKS];
    int n = multi_load(rt, list);
    memset(list, 0, sizeof(list));
    if (n == 0) {
        free(body);
        send_text(req, "400 Bad Request", "No networks saved. Add at least one network first.");
        return ESP_OK;
    }
    save_fields_from_body(rt, body);
    memset(body, 0, strlen(body));
    free(body);

    (void)setup_portal_clear_stay();
    send_text(req, NULL,
              rt->cfg.restart_on_done ? "Saved. Rebooting into normal operation..." : "Saved. Leaving setup...");
    rt->exit_ok = true;
    rt->done = true;
    return ESP_OK;
}
#endif /* SETUP_PORTAL_ENABLE_MULTI_NETWORK */

static esp_err_t get_root(httpd_req_t *req)
{
#if SETUP_PORTAL_ENABLE_MULTI_NETWORK
    return send_multi_page(req);
#else
    return send_form(req);
#endif
}

static esp_err_t get_captive_probe(httpd_req_t *req)
{
    return get_root(req);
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

static void save_fields_from_body(portal_runtime_t *rt, const char *body)
{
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
    save_options_from_body(rt, body);
}

static void save_options_from_body(portal_runtime_t *rt, const char *body)
{
    size_t n = option_count(rt);
    if (n == 0 || !rt->storage->save_options) {
        return;
    }
    bool checked[SETUP_PORTAL_MAX_OPTIONS] = {false};
    for (size_t i = 0; i < n; ++i) {
        char name[8];
        char tmp[8] = {0};
        option_form_name((unsigned)i, name, sizeof(name));
        checked[i] = setup_portal_form_get(body, name, tmp, sizeof(tmp)); /* absent = unticked */
    }
    uint8_t stored = 0;
    bool valid = false;
    load_stored_options(rt, &stored, &valid);
    uint8_t bits = setup_portal_options_apply(rt->cfg.options, n, stored, valid, checked);
    esp_err_t err = rt->storage->save_options(rt->storage->ctx, bits);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Saving option checkboxes failed: %s", esp_err_to_name(err));
    }
}

#if !SETUP_PORTAL_ENABLE_MULTI_NETWORK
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

    save_fields_from_body(rt, body);
    free(body);

    (void)setup_portal_clear_stay();
    rt->exit_ok = true;
    rt->done = true;

    httpd_resp_set_type(req, "text/html");
    httpd_resp_send(req, "<!DOCTYPE html><html><body><p>Saved. Leaving setup…</p></body></html>",
                    HTTPD_RESP_USE_STRLEN);
    return ESP_OK;
}
#endif /* !SETUP_PORTAL_ENABLE_MULTI_NETWORK */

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

#if SETUP_PORTAL_ENABLE_MULTI_NETWORK
static bool sta_has_ip(void)
{
    wifi_ap_record_t ap_info;
    if (esp_wifi_sta_get_ap_info(&ap_info) != ESP_OK) {
        return false;
    }
    esp_netif_t *sta_netif = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    esp_netif_ip_info_t ip;
    return sta_netif && esp_netif_get_ip_info(sta_netif, &ip) == ESP_OK && ip.ip.addr != 0;
}

/* One network, one attempt. Never logs the password. */
static bool sta_try_network(const setup_portal_wifi_cred_t *c, uint32_t timeout_ms)
{
    wifi_config_t sta = {0};
    memcpy(sta.sta.ssid, c->ssid, c->ssid_len < sizeof(sta.sta.ssid) ? c->ssid_len : sizeof(sta.sta.ssid));
    /* 64 chars = raw hex PSK (fills the field, no NUL), as WiFi.begin() accepts. */
    memcpy(sta.sta.password, c->password,
           c->pw_len < sizeof(sta.sta.password) ? c->pw_len : sizeof(sta.sta.password));
    (void)esp_wifi_disconnect();
    esp_err_t err = esp_wifi_set_config(WIFI_IF_STA, &sta);
    memset(&sta, 0, sizeof(sta));
    if (err != ESP_OK || esp_wifi_connect() != ESP_OK) {
        return false;
    }
    const uint32_t start = now_ms();
    while (now_ms() - start < timeout_ms) {
        if (sta_has_ip()) {
            return true;
        }
        vTaskDelay(pdMS_TO_TICKS(200));
    }
    (void)esp_wifi_disconnect();
    return false;
}

/* Web3E WiFiConnection::setupWifi order: saved order, N cycles. */
static esp_err_t sta_connect_list(const setup_portal_wifi_cred_t *list, int n, uint32_t per_ms, int cycles,
                                  int *connected_index)
{
    if (n <= 0) {
        return ESP_ERR_NOT_FOUND;
    }
    if (cycles < 1) {
        cycles = 1;
    }
    for (int cycle = 0; cycle < cycles; ++cycle) {
        ESP_LOGI(TAG, "Wi-Fi connection cycle %d of %d", cycle + 1, cycles);
        for (int i = 0; i < n; ++i) {
            ESP_LOGI(TAG, "Trying saved network %d of %d", i + 1, n);
            if (sta_try_network(&list[i], per_ms)) {
                if (connected_index) {
                    *connected_index = i;
                }
                return ESP_OK;
            }
            vTaskDelay(pdMS_TO_TICKS(1000));
        }
        if (cycle < cycles - 1) {
            vTaskDelay(pdMS_TO_TICKS(2000));
        }
    }
    return ESP_ERR_TIMEOUT;
}

int setup_portal_get_networks(setup_portal_storage_t *storage, setup_portal_wifi_cred_t *out, int max)
{
    if (!storage) {
        storage = setup_portal_storage_nvs_get();
    }
    int n = 0;
    if (!out || max <= 0 || !storage->load_networks ||
        storage->load_networks(storage->ctx, out, max, &n) != ESP_OK) {
        return 0;
    }
    return n;
}

esp_err_t setup_portal_set_networks(setup_portal_storage_t *storage, const setup_portal_wifi_cred_t *in,
                                    int count)
{
    if (!storage) {
        storage = setup_portal_storage_nvs_get();
    }
    if (!storage->save_networks) {
        return ESP_ERR_NOT_SUPPORTED;
    }
    return storage->save_networks(storage->ctx, in, count);
}

esp_err_t setup_portal_connect_saved(setup_portal_storage_t *storage, uint32_t per_network_timeout_ms,
                                     int cycles)
{
    setup_portal_wifi_cred_t *list = calloc(SETUP_PORTAL_MAX_NETWORKS, sizeof(*list));
    if (!list) {
        return ESP_ERR_NO_MEM;
    }
    int n = setup_portal_get_networks(storage, list, SETUP_PORTAL_MAX_NETWORKS);
    int idx = -1;
    esp_err_t err = sta_connect_list(list, n, per_network_timeout_ms ? per_network_timeout_ms : 30000, cycles,
                                     &idx);
    if (err == ESP_OK) {
        ESP_LOGI(TAG, "Connected to saved network %d of %d", idx + 1, n);
    }
    memset(list, 0, SETUP_PORTAL_MAX_NETWORKS * sizeof(*list));
    free(list);
    return err;
}

static bool try_saved_wifi(portal_runtime_t *rt)
{
    setup_portal_wifi_cred_t *list = calloc(SETUP_PORTAL_MAX_NETWORKS, sizeof(*list));
    if (!list) {
        return false;
    }
    int n = multi_load(rt, list);
    if (n == 0) {
        ESP_LOGI(TAG, "Timeout probe: no saved networks");
        free(list);
        return false;
    }
    ESP_LOGI(TAG, "Timeout probe: trying %d saved network(s) in order", n);
    bool ok = sta_connect_list(list, n, 15000, 1, NULL) == ESP_OK;
    memset(list, 0, SETUP_PORTAL_MAX_NETWORKS * sizeof(*list));
    free(list);
    if (ok) {
        ESP_LOGI(TAG, "Timeout probe: got IP");
        (void)esp_wifi_disconnect();
    } else {
        ESP_LOGI(TAG, "Timeout probe: no IP — keeping portal open");
    }
    return ok;
}
#else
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
#endif /* SETUP_PORTAL_ENABLE_MULTI_NETWORK */

static void harden_ap_protocol(void)
{
    /* Prefer legacy 11bgn SoftAP — 11ax SoftAP breaks some phone captive UIs on C6. */
    uint8_t proto = WIFI_PROTOCOL_11B | WIFI_PROTOCOL_11G | WIFI_PROTOCOL_11N;
    (void)esp_wifi_set_protocol(WIFI_IF_AP, proto);
    (void)esp_wifi_set_max_tx_power(40);
}

esp_err_t setup_portal_get_options(setup_portal_storage_t *storage, uint8_t *bits, bool *valid)
{
    if (!storage) {
        storage = setup_portal_storage_nvs_get();
    }
    if (bits) {
        *bits = 0;
    }
    if (valid) {
        *valid = false;
    }
    if (!storage->load_options) {
        return ESP_ERR_NOT_SUPPORTED;
    }
    uint8_t b = 0;
    bool v = false;
    esp_err_t err = storage->load_options(storage->ctx, &b, &v);
    if (err == ESP_OK) {
        if (bits) {
            *bits = b;
        }
        if (valid) {
            *valid = v;
        }
    }
    return err;
}

esp_err_t setup_portal_set_options(setup_portal_storage_t *storage, uint8_t bits)
{
    if (!storage) {
        storage = setup_portal_storage_nvs_get();
    }
    if (!storage->save_options) {
        return ESP_ERR_NOT_SUPPORTED;
    }
    return storage->save_options(storage->ctx, bits);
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
    if (rt->cfg.options && rt->cfg.option_count > SETUP_PORTAL_MAX_OPTIONS) {
        ESP_LOGW(TAG, "option_count=%u > %u — extra option checkboxes ignored", (unsigned)rt->cfg.option_count,
                 (unsigned)SETUP_PORTAL_MAX_OPTIONS);
    }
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
#if SETUP_PORTAL_ENABLE_MULTI_NETWORK
        {.uri = "/done", .method = HTTP_POST, .handler = post_done_multi},
        {.uri = "/save", .method = HTTP_POST, .handler = post_save_network},
        {.uri = "/remove", .method = HTTP_POST, .handler = post_remove_network},
        {.uri = "/list", .method = HTTP_GET, .handler = get_list},
#if SETUP_PORTAL_ENABLE_WIFI_SCAN
        {.uri = "/refresh", .method = HTTP_POST, .handler = post_refresh},
#endif
#else
        {.uri = "/done", .method = HTTP_POST, .handler = post_done},
#endif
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
    rt->scan_task_running = true;
    if (xTaskCreate(scan_task, "wifi_scan", 4096, rt, 3, NULL) != pdPASS) {
        rt->scan_task_running = false;
    }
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
    for (int i = 0; i < 100 && rt->scan_task_running; ++i) {
        vTaskDelay(pdMS_TO_TICKS(100)); /* let scan_task observe done (max ~10 s for a blocking scan) */
    }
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
