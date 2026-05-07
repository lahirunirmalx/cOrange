/*
 * cOrange - LVGL UI (smooth_ui_toolkit stack)
 * Single 480x320 window. Two panels (main / config) swapped via hidden flag.
 */
#include "orangehrm_client.h"

#include <lvgl.h>
#include <smooth_ui_toolkit.hpp>
#include <smooth_lvgl.hpp>

#include <SDL2/SDL.h>

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <mutex>
#include <string>
#include <thread>

extern "C" {
#include <json-c/json.h>
}

namespace {

constexpr int kMainW = 280;
constexpr int kMainH = 170;
constexpr int kConfigW = 440;
constexpr int kConfigH = 260;

constexpr int kNumConfigFields = 6;
constexpr int kPasswordFieldIdx = 3;
constexpr int kSecretFieldIdx = 5;
constexpr size_t kMaxFieldLen = 256;

const char *kConfigLabels[kNumConfigFields] = {
    "Base url", "Employee ID", "User Name", "Password", "Client ID", "Secret"
};

using smooth_ui_toolkit::lvgl_cpp::NumberFlow;

lv_display_t *g_disp = nullptr;
lv_obj_t *g_root = nullptr;
lv_obj_t *g_main_panel = nullptr;
lv_obj_t *g_config_panel = nullptr;
NumberFlow *g_flow_h = nullptr;
NumberFlow *g_flow_m = nullptr;
NumberFlow *g_flow_s = nullptr;
int g_last_h = -1, g_last_m = -1, g_last_s = -1;
lv_obj_t *g_lbl_now = nullptr;
lv_obj_t *g_fields[kNumConfigFields] = {};
lv_obj_t *g_show_pwd_lbl = nullptr;
lv_obj_t *g_show_secret_lbl = nullptr;
lv_group_t *g_input_group = nullptr;

bool g_show_password = false;
bool g_show_secret = false;
std::atomic<time_t> g_start_time{0};

Config g_config;
std::mutex g_config_mutex;

void write_log(const char *msg) {
    FILE *f = std::fopen("application.log", "a");
    if (!f) return;
    time_t t = std::time(nullptr);
    char tb[32];
    std::strftime(tb, sizeof(tb), "%Y-%m-%d %H:%M:%S", std::localtime(&t));
    std::fprintf(f, "[%s] %s\n", tb, msg);
    std::fclose(f);
}

int timezone_offset_minutes(time_t when) {
    struct tm *g = std::gmtime(&when);
    if (!g) return 0;
    struct tm gbuf = *g;
    gbuf.tm_isdst = -1;
    time_t utc_as_local = std::mktime(&gbuf);
    if (utc_as_local == (time_t)-1) return 0;
    return static_cast<int>(std::difftime(when, utc_as_local) / 60);
}

void format_time(time_t raw, char *day, size_t day_sz, char *tm_buf, size_t tm_sz,
                 char *tz, size_t tz_sz) {
    struct tm *info = std::localtime(&raw);
    if (!info) {
        std::snprintf(day, day_sz, "1970-01-01");
        std::snprintf(tm_buf, tm_sz, "00:00");
        std::snprintf(tz, tz_sz, "+0.0");
        return;
    }
    std::strftime(day, day_sz, "%Y-%m-%d", info);
    std::strftime(tm_buf, tm_sz, "%H:%M", info);
    int off = timezone_offset_minutes(raw);
    std::snprintf(tz, tz_sz, "%+05.1f", off / 60.0f);
}

void split_elapsed(double elapsed, int &h, int &m, int &s) {
    int total = static_cast<int>(elapsed);
    if (total < 0) total = 0;
    h = total / 3600;
    m = (total / 60) % 60;
    s = total % 60;
}

struct PunchData {
    time_t start_time;
    time_t stop_time;
    std::string base_url;
    std::string username;
    std::string password;
    std::string employee_id;
    std::string client_id;
    std::string client_secret;
    std::string type;
};

void submit_attendance(PunchData p) {
    Config tc;
    std::memset(&tc, 0, sizeof(tc));
    tc.base_url      = const_cast<char *>(p.base_url.c_str());
    tc.username      = const_cast<char *>(p.username.c_str());
    tc.password      = const_cast<char *>(p.password.c_str());
    tc.client_id     = const_cast<char *>(p.client_id.c_str());
    tc.client_secret = const_cast<char *>(p.client_secret.c_str());
    tc.type          = const_cast<char *>(p.type.c_str());

    ResponseBuffer resp;
    if (response_buffer_init(&resp, MAX_RESPONSE_SIZE) != 0) return;

    char start_day[32], start_tm[32], start_tz[16];
    char end_day[32], end_tm[32], end_tz[16];
    format_time(p.start_time, start_day, sizeof(start_day), start_tm, sizeof(start_tm), start_tz, sizeof(start_tz));
    format_time(p.stop_time,  end_day,   sizeof(end_day),   end_tm,   sizeof(end_tm),   end_tz,   sizeof(end_tz));

    const char *emp_num = !p.employee_id.empty() ? p.employee_id.c_str() : p.username.c_str();

    json_object *body = json_object_new_object();
    if (!body) {
        response_buffer_free(&resp);
        return;
    }
    json_object_object_add(body, "empNumber",                json_object_new_string(emp_num));
    json_object_object_add(body, "punchInDate",              json_object_new_string(start_day));
    json_object_object_add(body, "punchInTime",              json_object_new_string(start_tm));
    json_object_object_add(body, "punchInTimezoneOffset",    json_object_new_string(start_tz));
    json_object_object_add(body, "punchInNote",              json_object_new_string("App In"));
    json_object_object_add(body, "punchOutDate",             json_object_new_string(end_day));
    json_object_object_add(body, "punchOutTime",             json_object_new_string(end_tm));
    json_object_object_add(body, "punchOutTimezoneOffset",   json_object_new_string(end_tz));
    json_object_object_add(body, "punchOutNote",             json_object_new_string("App out"));

    if (get_token(&tc) != 0) {
        write_log("Failed to obtain access token");
    } else if (post_request("/api/attendanceRecords",
                            json_object_to_json_string_ext(body, JSON_C_TO_STRING_PLAIN),
                            &tc, &resp) != 0) {
        write_log("POST attendance failed");
    } else {
        json_object *parsed = json_tokener_parse(resp.buffer);
        if (parsed) {
            json_object *so = nullptr;
            if (json_object_object_get_ex(parsed, "success", &so)) {
                const char *sv = json_object_get_string(so);
                if (sv && std::strcmp(sv, "false") == 0) write_log("API reported success=false");
            }
            json_object_put(parsed);
        }
    }

    json_object_put(body);
    free(tc.access_token);
    response_buffer_free(&resp);
}

const char *cfg_or_empty(const char *s) { return s ? s : ""; }

void populate_fields_from_config() {
    std::lock_guard<std::mutex> lk(g_config_mutex);
    lv_textarea_set_text(g_fields[0], cfg_or_empty(g_config.base_url));
    lv_textarea_set_text(g_fields[1], cfg_or_empty(g_config.employee_id));
    lv_textarea_set_text(g_fields[2], cfg_or_empty(g_config.username));
    lv_textarea_set_text(g_fields[3], cfg_or_empty(g_config.password));
    lv_textarea_set_text(g_fields[4], cfg_or_empty(g_config.client_id));
    lv_textarea_set_text(g_fields[5], cfg_or_empty(g_config.client_secret));
}

bool save_fields_to_config() {
    {
        std::lock_guard<std::mutex> lk(g_config_mutex);
        config_free(&g_config);
        std::memset(&g_config, 0, sizeof(g_config));
        g_config.base_url      = strdup(lv_textarea_get_text(g_fields[0]));
        g_config.employee_id   = strdup(lv_textarea_get_text(g_fields[1]));
        g_config.username      = strdup(lv_textarea_get_text(g_fields[2]));
        g_config.password      = strdup(lv_textarea_get_text(g_fields[3]));
        g_config.client_id     = strdup(lv_textarea_get_text(g_fields[4]));
        g_config.client_secret = strdup(lv_textarea_get_text(g_fields[5]));
        g_config.type          = strdup("password");
    }
    int rc;
    {
        std::lock_guard<std::mutex> lk(g_config_mutex);
        rc = save_config(&g_config);
    }
    return rc == 0;
}

void switch_panel(lv_obj_t *to_show, lv_obj_t *to_hide, int w, int h, const char *title) {
    lv_obj_add_flag(to_hide, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(to_show, LV_OBJ_FLAG_HIDDEN);
    lv_obj_set_size(g_root, w, h);
    lv_display_set_resolution(g_disp, w, h);
    lv_sdl_window_set_title(g_disp, title);
    lv_obj_invalidate(g_root);
    lv_refr_now(g_disp);
}

void show_main() {
    switch_panel(g_main_panel, g_config_panel, kMainW, kMainH, "cOrange");
}

void show_config() {
    populate_fields_from_config();
    g_show_password = false;
    g_show_secret = false;
    lv_textarea_set_password_mode(g_fields[kPasswordFieldIdx], true);
    lv_textarea_set_password_mode(g_fields[kSecretFieldIdx], true);
    if (g_show_pwd_lbl) lv_label_set_text(g_show_pwd_lbl, "Show");
    if (g_show_secret_lbl) lv_label_set_text(g_show_secret_lbl, "Show");
    switch_panel(g_config_panel, g_main_panel, kConfigW, kConfigH, "Configuration");
}

void on_btn_start(lv_event_t *) { g_start_time.store(std::time(nullptr)); }

void on_btn_stop(lv_event_t *) {
    time_t st = g_start_time.load();
    if (st == 0) return;
    time_t end = std::time(nullptr);

    PunchData p;
    p.start_time = st;
    p.stop_time = end;
    {
        std::lock_guard<std::mutex> lk(g_config_mutex);
        p.base_url      = cfg_or_empty(g_config.base_url);
        p.username      = cfg_or_empty(g_config.username);
        p.password      = cfg_or_empty(g_config.password);
        p.employee_id   = cfg_or_empty(g_config.employee_id);
        p.client_id     = cfg_or_empty(g_config.client_id);
        p.client_secret = cfg_or_empty(g_config.client_secret);
        p.type          = g_config.type ? g_config.type : "password";
    }
    g_start_time.store(0);
    std::thread(submit_attendance, std::move(p)).detach();
}

void on_btn_conf(lv_event_t *)  { show_config(); }
void on_btn_close(lv_event_t *) { show_main(); }
void on_btn_save(lv_event_t *)  { if (save_fields_to_config()) show_main(); }

void on_show_password(lv_event_t *) {
    g_show_password = !g_show_password;
    lv_textarea_set_password_mode(g_fields[kPasswordFieldIdx], !g_show_password);
    lv_label_set_text(g_show_pwd_lbl, g_show_password ? "Hide" : "Show");
}

void on_show_secret(lv_event_t *) {
    g_show_secret = !g_show_secret;
    lv_textarea_set_password_mode(g_fields[kSecretFieldIdx], !g_show_secret);
    lv_label_set_text(g_show_secret_lbl, g_show_secret ? "Hide" : "Show");
}

void on_textarea_focus_grab(lv_event_t *e) {
    lv_obj_t *ta = (lv_obj_t *)lv_event_get_target(e);
    if (g_input_group) lv_group_focus_obj(ta);
}

void tick_timer(lv_timer_t *) {
    char buf[64];
    time_t st = g_start_time.load();
    double el = (st != 0) ? std::difftime(std::time(nullptr), st) : 0;
    int h, m, s;
    split_elapsed(el, h, m, s);
    if (h != g_last_h) { g_flow_h->setValue(h); g_last_h = h; }
    if (m != g_last_m) { g_flow_m->setValue(m); g_last_m = m; }
    if (s != g_last_s) { g_flow_s->setValue(s); g_last_s = s; }

    time_t now = std::time(nullptr);
    struct tm *info = std::localtime(&now);
    if (info) {
        std::strftime(buf, sizeof(buf), "%H:%M  %Y-%m-%d", info);
        lv_label_set_text(g_lbl_now, buf);
    }
}

lv_obj_t *make_button(lv_obj_t *parent, const char *text, lv_event_cb_t cb, int w = 64, int h = 28) {
    lv_obj_t *btn = lv_button_create(parent);
    lv_obj_set_size(btn, w, h);
    lv_obj_set_style_text_font(btn, &lv_font_montserrat_14, 0);
    lv_obj_t *lbl = lv_label_create(btn);
    lv_label_set_text(lbl, text);
    lv_obj_center(lbl);
    lv_obj_add_event_cb(btn, cb, LV_EVENT_CLICKED, nullptr);
    return btn;
}

void build_main_panel() {
    g_main_panel = lv_obj_create(g_root);
    lv_obj_remove_style_all(g_main_panel);
    lv_obj_set_size(g_main_panel, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(g_main_panel, lv_color_hex(0x2A2A2E), 0);
    lv_obj_set_style_bg_opa(g_main_panel, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_top(g_main_panel, 4, 0);
    lv_obj_set_style_pad_bottom(g_main_panel, 6, 0);
    lv_obj_set_style_pad_left(g_main_panel, 6, 0);
    lv_obj_set_style_pad_right(g_main_panel, 6, 0);
    lv_obj_set_style_text_color(g_main_panel, lv_color_hex(0xE0E0E0), 0);
    lv_obj_set_flex_flow(g_main_panel, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(g_main_panel, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(g_main_panel, 2, 0);
    lv_obj_clear_flag(g_main_panel, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *flow_row = lv_obj_create(g_main_panel);
    lv_obj_remove_style_all(flow_row);
    lv_obj_set_size(flow_row, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(flow_row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(flow_row, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(flow_row, 0, 0);
    lv_obj_clear_flag(flow_row, LV_OBJ_FLAG_SCROLLABLE);

    auto setup_flow = [](lv_obj_t *parent, const std::string &suffix) {
        auto *flow = new NumberFlow(parent);
        flow->setTextFont(&lv_font_montserrat_46);
        flow->setTextColor(lv_color_hex(0x78DC78));
        flow->minDigits = 2;
        flow->setSuffix(suffix);
        flow->init();
        return flow;
    };
    g_flow_h = setup_flow(flow_row, ":");
    g_flow_m = setup_flow(flow_row, ":");
    g_flow_s = setup_flow(flow_row, "");

    g_lbl_now = lv_label_create(g_main_panel);
    lv_obj_set_style_text_font(g_lbl_now, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(g_lbl_now, lv_color_hex(0xA0A0A0), 0);
    lv_label_set_text(g_lbl_now, "");

    lv_obj_t *row = lv_obj_create(g_main_panel);
    lv_obj_remove_style_all(row);
    lv_obj_set_size(row, LV_PCT(100), 32);
    lv_obj_set_style_pad_top(row, 4, 0);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(row, 8, 0);
    lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);

    make_button(row, "Start", on_btn_start, 60);
    make_button(row, "Stop",  on_btn_stop,  60);
    make_button(row, "Conf",  on_btn_conf,  60);
}

void make_field_row(lv_obj_t *parent, int idx, bool with_show_btn,
                    lv_event_cb_t show_cb, lv_obj_t **out_show_lbl) {
    lv_obj_t *row = lv_obj_create(parent);
    lv_obj_remove_style_all(row);
    lv_obj_set_size(row, LV_PCT(100), 28);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(row, 6, 0);
    lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *lbl = lv_label_create(row);
    lv_obj_set_width(lbl, 90);
    lv_obj_set_style_text_font(lbl, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(lbl, lv_color_hex(0xC0C0C0), 0);
    lv_label_set_text(lbl, kConfigLabels[idx]);

    lv_obj_t *ta = lv_textarea_create(row);
    lv_obj_set_height(ta, 26);
    lv_obj_set_flex_grow(ta, 1);
    lv_textarea_set_one_line(ta, true);
    lv_textarea_set_max_length(ta, kMaxFieldLen - 1);
    lv_obj_set_style_text_font(ta, &lv_font_montserrat_14, 0);
    lv_obj_set_style_pad_all(ta, 3, 0);
    lv_obj_add_event_cb(ta, on_textarea_focus_grab, LV_EVENT_CLICKED, nullptr);
    lv_group_add_obj(g_input_group, ta);
    g_fields[idx] = ta;

    if (with_show_btn) {
        lv_obj_t *btn = lv_button_create(row);
        lv_obj_set_size(btn, 50, 26);
        lv_obj_t *blbl = lv_label_create(btn);
        lv_label_set_text(blbl, "Show");
        lv_obj_center(blbl);
        lv_obj_set_style_text_font(blbl, &lv_font_montserrat_14, 0);
        lv_obj_add_event_cb(btn, show_cb, LV_EVENT_CLICKED, nullptr);
        if (out_show_lbl) *out_show_lbl = blbl;
    }
}

void build_config_panel() {
    g_config_panel = lv_obj_create(g_root);
    lv_obj_remove_style_all(g_config_panel);
    lv_obj_set_size(g_config_panel, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(g_config_panel, lv_color_hex(0x2A2A2E), 0);
    lv_obj_set_style_bg_opa(g_config_panel, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_all(g_config_panel, 8, 0);
    lv_obj_set_style_text_color(g_config_panel, lv_color_hex(0xE0E0E0), 0);
    lv_obj_set_flex_flow(g_config_panel, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(g_config_panel, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_set_style_pad_row(g_config_panel, 2, 0);
    lv_obj_clear_flag(g_config_panel, LV_OBJ_FLAG_SCROLLABLE);

    for (int i = 0; i < kNumConfigFields; ++i) {
        if (i == kPasswordFieldIdx)
            make_field_row(g_config_panel, i, true, on_show_password, &g_show_pwd_lbl);
        else if (i == kSecretFieldIdx)
            make_field_row(g_config_panel, i, true, on_show_secret, &g_show_secret_lbl);
        else
            make_field_row(g_config_panel, i, false, nullptr, nullptr);
    }
    lv_textarea_set_password_mode(g_fields[kPasswordFieldIdx], true);
    lv_textarea_set_password_mode(g_fields[kSecretFieldIdx], true);

    lv_obj_t *btn_row = lv_obj_create(g_config_panel);
    lv_obj_remove_style_all(btn_row);
    lv_obj_set_size(btn_row, LV_PCT(100), 32);
    lv_obj_set_style_pad_top(btn_row, 4, 0);
    lv_obj_set_flex_flow(btn_row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(btn_row, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(btn_row, 6, 0);
    lv_obj_clear_flag(btn_row, LV_OBJ_FLAG_SCROLLABLE);

    make_button(btn_row, "Close", on_btn_close, 60, 26);
    make_button(btn_row, "Save",  on_btn_save,  60, 26);
}

void on_global_key(lv_event_t *e) {
    uint32_t key = lv_event_get_key(e);
    if (key == LV_KEY_ESC && !lv_obj_has_flag(g_config_panel, LV_OBJ_FLAG_HIDDEN)) {
        show_main();
    }
}

}  // namespace

int main(int argc, char *argv[]) {
    (void)argc; (void)argv;

    if (orangehrm_client_init() != 0) {
        write_log("Failed to init OrangeHRM client");
        return -1;
    }

    {
        std::lock_guard<std::mutex> lk(g_config_mutex);
        std::memset(&g_config, 0, sizeof(g_config));
        if (load_config(&g_config) != 0) {
            std::memset(&g_config, 0, sizeof(g_config));
            g_config.type = strdup("password");
        }
    }

    lv_init();

    g_disp = lv_sdl_window_create(kMainW, kMainH);
    if (!g_disp) {
        write_log("lv_sdl_window_create failed");
        orangehrm_client_cleanup();
        return -1;
    }
    lv_sdl_window_set_title(g_disp, "cOrange");
    lv_sdl_window_set_resizeable(g_disp, false);

    lv_sdl_mouse_create();
    lv_indev_t *kbd = lv_sdl_keyboard_create();

    g_input_group = lv_group_create();
    lv_indev_set_group(kbd, g_input_group);

    g_root = lv_screen_active();
    lv_obj_set_style_bg_color(g_root, lv_color_hex(0x2A2A2E), 0);
    lv_obj_set_style_text_font(g_root, &lv_font_montserrat_14, 0);
    lv_obj_set_style_pad_all(g_root, 0, 0);
    lv_obj_clear_flag(g_root, LV_OBJ_FLAG_SCROLLABLE);

    build_main_panel();
    build_config_panel();
    show_main();

    lv_obj_add_event_cb(g_root, on_global_key, LV_EVENT_KEY, nullptr);

    lv_timer_create(tick_timer, 250, nullptr);

    while (true) {
        if (g_flow_h) g_flow_h->update();
        if (g_flow_m) g_flow_m->update();
        if (g_flow_s) g_flow_s->update();
        uint32_t wait = lv_timer_handler();
        if (wait > 16) wait = 16;
        SDL_Delay(wait);
    }

    return 0;
}
