/*
 * cOrange - SDL UI
 * Main screen: timer, start/stop, config button.
 * Config screen: base_url, employee_id, username, password, client_id, client_secret; Save/Close.
 * Config stored in config.json with password and client_secret encrypted.
 */
#include "orangehrm_client.h"
#include <SDL.h>
#include <SDL_ttf.h>
#ifdef USE_SDL_IMAGE
#include <SDL_image.h>
#endif
#include <stdio.h>
#include <stdlib.h>
#include <stddef.h>
#include <string.h>
#include <time.h>
#include <pthread.h>
#include <json-c/json.h>

#define APP_TITLE "cOrange"
#define CONFIG_TITLE "Configuration"
#define PAD           6
#define BTN_W         52
#define BTN_H         24
#define BTN_GAP       10
#define WIN_W_MAIN    (2 * PAD + 3 * BTN_W + 2 * BTN_GAP)
#define WIN_H_MAIN    84
#define WIN_W_CONFIG  400
#define WIN_H_CONFIG  (PAD + 6 * 22 + 4 + 22 + PAD)
#define SHOW_BTN_W    36
#define PASSWORD_FIELD_IDX  3
#define SECRET_FIELD_IDX    5
#define FONT_SIZE_BIG    28
#define FONT_SIZE_NORMAL 14
#define FONT_SIZE_SMALL  12
#define MAX_FIELD_LEN    256
#define NUM_CONFIG_FIELDS 6
#define TIMER_INTERVAL_MS 1000

typedef enum { SCREEN_MAIN, SCREEN_CONFIG } Screen;

static SDL_Window   *g_win = NULL;
static SDL_Renderer *g_ren = NULL;
static TTF_Font     *g_font_big = NULL;
static TTF_Font     *g_font_normal = NULL;
static TTF_Font     *g_font_small = NULL;

static time_t g_start_time = 0;
static time_t g_stop_time = 0;
static Screen g_screen = SCREEN_MAIN;
static Config g_config;
static pthread_mutex_t g_config_mutex = PTHREAD_MUTEX_INITIALIZER;

/* Config UI state */
static const char *g_config_labels[] = {
    "Base url", "Employee ID", "User Name", "Password", "Client ID", "Secret"
};
static char g_config_bufs[NUM_CONFIG_FIELDS][MAX_FIELD_LEN];
static int  g_config_focus = -1;  /* which field has focus, -1 = none */
static int  g_config_cursor_blink = 0;

/* Button rects (main screen) */
static SDL_Rect g_rect_start, g_rect_stop, g_rect_conf;
/* Config screen */
static SDL_Rect g_rect_config_close, g_rect_config_save;
static SDL_Rect g_rect_config_fields[NUM_CONFIG_FIELDS];
static SDL_Rect g_rect_show_password, g_rect_show_secret;  /* temporary view buttons */
static int g_show_password = 0;  /* 1 = show password field plain */
static int g_show_secret   = 0;  /* 1 = show secret field plain */

typedef struct {
    time_t start_time;
    time_t stop_time;
    char employee_id[256];
    char username[256];
    char base_url[512];
    char client_id[256];
    char client_secret[256];
    char password[256];
    char type[64];
} PunchThreadData;

/**
 * Get timezone offset in minutes (local - UTC). Positive = east of UTC.
 * Uses system timezone (TZ / system setting); portable (no tm_gmtoff).
 */
static int get_timezone_offset_minutes(time_t when) {
    struct tm *g = gmtime(&when);
    if (!g) return 0;
    struct tm gbuf = *g;
    gbuf.tm_isdst = -1;
    time_t utc_as_local = mktime(&gbuf);
    if (utc_as_local == (time_t)-1) return 0;
    return (int)difftime(when, utc_as_local) / 60;
}

static void format_time(time_t raw, char *day_buf, size_t day_sz,
                        char *time_buf, size_t time_sz,
                        char *tz_buf, size_t tz_sz) {
    struct tm *tm_info = localtime(&raw);
    if (!tm_info) {
        snprintf(day_buf, day_sz, "1970-01-01");
        snprintf(time_buf, time_sz, "00:00");
        snprintf(tz_buf, tz_sz, "+0.0");
        return;
    }
    strftime(day_buf, day_sz, "%Y-%m-%d", tm_info);
    strftime(time_buf, time_sz, "%H:%M", tm_info);
    int offset_min = get_timezone_offset_minutes(raw);
    float hours_offset = offset_min / 60.0f;
    snprintf(tz_buf, tz_sz, "%+05.1f", hours_offset);
}

static void format_elapsed(double elapsed, char *buf, size_t sz) {
    int h = (int)(elapsed / 3600);
    int m = (int)((elapsed - h * 3600) / 60);
    int s = (int)(elapsed - h * 3600 - m * 60);
    snprintf(buf, sz, "%02d:%02d:%02d", h, m, s);
}

static void write_log(const char *msg) {
    FILE *f = fopen("application.log", "a");
    if (f) {
        time_t t = time(NULL);
        char tb[32];
        strftime(tb, sizeof(tb), "%Y-%m-%d %H:%M:%S", localtime(&t));
        fprintf(f, "[%s] %s\n", tb, msg);
        fclose(f);
    }
}

static void *submit_attendance_thread(void *arg) {
    PunchThreadData *p = (PunchThreadData *)arg;
    Config tc;
    ResponseBuffer resp;
    struct json_object *json_obj = NULL, *parsed = NULL;
    char start_day[32], start_time[32], start_tz[16];
    char end_day[32], end_time[32], end_tz[16];
    const char *emp_num = p->employee_id[0] ? p->employee_id : p->username;
    int success = 1;

    if (response_buffer_init(&resp, MAX_RESPONSE_SIZE) != 0) {
        free(p);
        return NULL;
    }

    format_time(p->start_time, start_day, sizeof(start_day), start_time, sizeof(start_time), start_tz, sizeof(start_tz));
    format_time(p->stop_time, end_day, sizeof(end_day), end_time, sizeof(end_time), end_tz, sizeof(end_tz));

    json_obj = json_object_new_object();
    if (!json_obj) { success = 0; goto out; }
    json_object_object_add(json_obj, "empNumber", json_object_new_string(emp_num));
    json_object_object_add(json_obj, "punchInDate", json_object_new_string(start_day));
    json_object_object_add(json_obj, "punchInTime", json_object_new_string(start_time));
    json_object_object_add(json_obj, "punchInTimezoneOffset", json_object_new_string(start_tz));
    json_object_object_add(json_obj, "punchInNote", json_object_new_string("App In"));
    json_object_object_add(json_obj, "punchOutDate", json_object_new_string(end_day));
    json_object_object_add(json_obj, "punchOutTime", json_object_new_string(end_time));
    json_object_object_add(json_obj, "punchOutTimezoneOffset", json_object_new_string(end_tz));
    json_object_object_add(json_obj, "punchOutNote", json_object_new_string("App out"));

    memset(&tc, 0, sizeof(Config));
    tc.base_url = p->base_url;
    tc.username = p->username;
    tc.password = p->password;
    tc.client_id = p->client_id;
    tc.client_secret = p->client_secret;
    tc.type = p->type;

    if (get_token(&tc) != 0) {
        write_log("Failed to obtain access token");
        success = 0;
        goto out;
    }
    if (post_request("/api/attendanceRecords", json_object_to_json_string_ext(json_obj, JSON_C_TO_STRING_PLAIN), &tc, &resp) != 0) {
        write_log("POST attendance failed");
        success = 0;
        goto out;
    }
    parsed = json_tokener_parse(resp.buffer);
    if (parsed) {
        struct json_object *so;
        if (json_object_object_get_ex(parsed, "success", &so)) {
            const char *sv = json_object_get_string(so);
            if (sv && strcmp(sv, "false") == 0) success = 0;
        }
        json_object_put(parsed);
    }

out:
    if (json_obj) json_object_put(json_obj);
    free(tc.access_token);
    response_buffer_free(&resp);
    free(p);
    return NULL;
}

static void config_bufs_from_config(void) {
    pthread_mutex_lock(&g_config_mutex);
    snprintf(g_config_bufs[0], MAX_FIELD_LEN, "%s", g_config.base_url ? g_config.base_url : "");
    snprintf(g_config_bufs[1], MAX_FIELD_LEN, "%s", g_config.employee_id ? g_config.employee_id : "");
    snprintf(g_config_bufs[2], MAX_FIELD_LEN, "%s", g_config.username ? g_config.username : "");
    snprintf(g_config_bufs[3], MAX_FIELD_LEN, "%s", g_config.password ? g_config.password : "");
    snprintf(g_config_bufs[4], MAX_FIELD_LEN, "%s", g_config.client_id ? g_config.client_id : "");
    snprintf(g_config_bufs[5], MAX_FIELD_LEN, "%s", g_config.client_secret ? g_config.client_secret : "");
    pthread_mutex_unlock(&g_config_mutex);
}

static void config_from_bufs(void) {
    pthread_mutex_lock(&g_config_mutex);
    config_free(&g_config);
    memset(&g_config, 0, sizeof(Config));
    g_config.base_url     = strdup(g_config_bufs[0]);
    g_config.employee_id  = strdup(g_config_bufs[1]);
    g_config.username     = strdup(g_config_bufs[2]);
    g_config.password     = strdup(g_config_bufs[3]);
    g_config.client_id    = strdup(g_config_bufs[4]);
    g_config.client_secret= strdup(g_config_bufs[5]);
    g_config.type         = strdup("password");
    pthread_mutex_unlock(&g_config_mutex);
}

static void draw_text(const char *text, int x, int y, TTF_Font *font, SDL_Color color) {
    SDL_Surface *surf;
    SDL_Texture *tex;
    if (!text || !font) return;
    surf = TTF_RenderUTF8_Blended(font, text, color);
    if (!surf) return;
    tex = SDL_CreateTextureFromSurface(g_ren, surf);
    SDL_FreeSurface(surf);
    if (!tex) return;
    int w, h;
    SDL_QueryTexture(tex, NULL, NULL, &w, &h);
    SDL_Rect r = { x, y, w, h };
    SDL_RenderCopy(g_ren, tex, NULL, &r);
    SDL_DestroyTexture(tex);
}

static void draw_main_screen(void) {
    char buf[64];
    time_t now = time(NULL);
    double elapsed = (g_start_time != 0) ? difftime(now, g_start_time) : 0;
    struct tm *tm_info = localtime(&now);
    SDL_Color fg = { 220, 220, 220, 255 };
    SDL_Color green = { 120, 220, 120, 255 };
    SDL_Color dim = { 160, 160, 160, 255 };
    int row1_y = PAD;
    int row2_y = PAD + 26;
    int row3_y = PAD + 44;

    SDL_SetRenderDrawColor(g_ren, 42, 42, 46, 255);
    SDL_RenderClear(g_ren);

    /* Row 1: elapsed time centered */
    format_elapsed(elapsed, buf, sizeof(buf));
    {
        int tw = 0;
        TTF_SizeUTF8(g_font_big, buf, &tw, NULL);
        draw_text(buf, (WIN_W_MAIN - tw) / 2, row1_y - 2, g_font_big, green);
    }

    /* Row 2: date/time centered */
    if (tm_info) {
        strftime(buf, sizeof(buf), "%H:%M  %Y-%m-%d", tm_info);
        {
            int tw2 = 0;
            TTF_SizeUTF8(g_font_small, buf, &tw2, NULL);
            draw_text(buf, (WIN_W_MAIN - tw2) / 2, row2_y, g_font_small, dim);
        }
    }

    /* Row 3: three buttons centered, equal spacing */
    {
        int total_w = 3 * BTN_W + 2 * BTN_GAP;
        int row3_x = (WIN_W_MAIN - total_w) / 2;
        g_rect_start.x = row3_x;                          g_rect_start.y = row3_y; g_rect_start.w = BTN_W; g_rect_start.h = BTN_H;
        g_rect_stop.x  = row3_x + BTN_W + BTN_GAP;        g_rect_stop.y  = row3_y; g_rect_stop.w  = BTN_W; g_rect_stop.h  = BTN_H;
        g_rect_conf.x  = row3_x + 2 * (BTN_W + BTN_GAP);  g_rect_conf.y  = row3_y; g_rect_conf.w  = BTN_W; g_rect_conf.h  = BTN_H;
    }

    SDL_SetRenderDrawColor(g_ren, 60, 60, 64, 255);
    SDL_RenderFillRect(g_ren, &g_rect_start);
    SDL_RenderFillRect(g_ren, &g_rect_stop);
    SDL_RenderFillRect(g_ren, &g_rect_conf);
    SDL_SetRenderDrawColor(g_ren, 90, 90, 95, 255);
    SDL_RenderDrawRect(g_ren, &g_rect_start);
    SDL_RenderDrawRect(g_ren, &g_rect_stop);
    SDL_RenderDrawRect(g_ren, &g_rect_conf);

    draw_text("Start", g_rect_start.x + 10, g_rect_start.y + 4, g_font_small, fg);
    draw_text("Stop",  g_rect_stop.x  + 14, g_rect_stop.y  + 4, g_font_small, fg);
    draw_text("Conf",  g_rect_conf.x  + 14, g_rect_conf.y  + 4, g_font_small, fg);
}

static void draw_config_screen(void) {
    int i, y, label_w = 72, field_w = (WIN_W_CONFIG - PAD - label_w - 6 - PAD), row_h = 22, margin = PAD;
    int field_w_sensitive;  /* password/secret use shorter width for Show button */

    SDL_Color fg = { 220, 220, 220, 255 };
    SDL_Color dim = { 140, 140, 140, 255 };

    SDL_SetRenderDrawColor(g_ren, 42, 42, 46, 255);
    SDL_RenderClear(g_ren);

    y = margin;
    for (i = 0; i < NUM_CONFIG_FIELDS; i++) {
        field_w_sensitive = (i == PASSWORD_FIELD_IDX || i == SECRET_FIELD_IDX) ? (field_w - SHOW_BTN_W - 2) : field_w;
        g_rect_config_fields[i].x = margin + label_w + 6;
        g_rect_config_fields[i].y = y;
        g_rect_config_fields[i].w = field_w_sensitive;
        g_rect_config_fields[i].h = 20;

        draw_text(g_config_labels[i], margin, y + 2, g_font_small, dim);
        SDL_SetRenderDrawColor(g_ren, 28, 28, 30, 255);
        SDL_RenderFillRect(g_ren, &g_rect_config_fields[i]);
        SDL_SetRenderDrawColor(g_ren, 70, 70, 75, 255);
        SDL_RenderDrawRect(g_ren, &g_rect_config_fields[i]);

        if (i == PASSWORD_FIELD_IDX) {
            g_rect_show_password.x = g_rect_config_fields[i].x + g_rect_config_fields[i].w + 2;
            g_rect_show_password.y = y;
            g_rect_show_password.w = SHOW_BTN_W;
            g_rect_show_password.h = 20;
            SDL_SetRenderDrawColor(g_ren, 50, 50, 55, 255);
            SDL_RenderFillRect(g_ren, &g_rect_show_password);
            SDL_SetRenderDrawColor(g_ren, 90, 90, 95, 255);
            SDL_RenderDrawRect(g_ren, &g_rect_show_password);
            draw_text(g_show_password ? "Hide" : "Show", g_rect_show_password.x + 4, g_rect_show_password.y + 2, g_font_small, fg);
            if (g_show_password) {
                draw_text(g_config_bufs[i][0] ? g_config_bufs[i] : "", g_rect_config_fields[i].x + 3, g_rect_config_fields[i].y + 2, g_font_small, fg);
            } else {
                size_t len = strnlen(g_config_bufs[i], MAX_FIELD_LEN);
                if (len > 0) {
                    char mask[MAX_FIELD_LEN + 1];
                    memset(mask, '*', len);
                    mask[len] = '\0';
                    draw_text(mask, g_rect_config_fields[i].x + 3, g_rect_config_fields[i].y + 2, g_font_small, fg);
                }
            }
            if (g_config_focus == i && (g_config_cursor_blink / 20) % 2 == 0) {
                int cw;
                TTF_SizeUTF8(g_font_small, g_config_bufs[i], &cw, NULL);
                SDL_RenderDrawLine(g_ren, g_rect_config_fields[i].x + 3 + cw, g_rect_config_fields[i].y + 2,
                                  g_rect_config_fields[i].x + 3 + cw, g_rect_config_fields[i].y + 18);
            }
        } else if (i == SECRET_FIELD_IDX) {
            g_rect_show_secret.x = g_rect_config_fields[i].x + g_rect_config_fields[i].w + 2;
            g_rect_show_secret.y = y;
            g_rect_show_secret.w = SHOW_BTN_W;
            g_rect_show_secret.h = 20;
            SDL_SetRenderDrawColor(g_ren, 50, 50, 55, 255);
            SDL_RenderFillRect(g_ren, &g_rect_show_secret);
            SDL_SetRenderDrawColor(g_ren, 90, 90, 95, 255);
            SDL_RenderDrawRect(g_ren, &g_rect_show_secret);
            draw_text(g_show_secret ? "Hide" : "Show", g_rect_show_secret.x + 4, g_rect_show_secret.y + 2, g_font_small, fg);
            if (g_show_secret) {
                draw_text(g_config_bufs[i][0] ? g_config_bufs[i] : "", g_rect_config_fields[i].x + 3, g_rect_config_fields[i].y + 2, g_font_small, fg);
            } else {
                size_t len = strnlen(g_config_bufs[i], MAX_FIELD_LEN);
                if (len > 0) {
                    char mask[MAX_FIELD_LEN + 1];
                    memset(mask, '*', len);
                    mask[len] = '\0';
                    draw_text(mask, g_rect_config_fields[i].x + 3, g_rect_config_fields[i].y + 2, g_font_small, fg);
                }
            }
            if (g_config_focus == i && (g_config_cursor_blink / 20) % 2 == 0) {
                int cw;
                TTF_SizeUTF8(g_font_small, g_config_bufs[i], &cw, NULL);
                SDL_RenderDrawLine(g_ren, g_rect_config_fields[i].x + 3 + cw, g_rect_config_fields[i].y + 2,
                                  g_rect_config_fields[i].x + 3 + cw, g_rect_config_fields[i].y + 18);
            }
        } else {
            draw_text(g_config_bufs[i][0] ? g_config_bufs[i] : "", g_rect_config_fields[i].x + 3, g_rect_config_fields[i].y + 2, g_font_small, fg);
            if (g_config_focus == i && (g_config_cursor_blink / 20) % 2 == 0) {
                int cw;
                TTF_SizeUTF8(g_font_small, g_config_bufs[i], &cw, NULL);
                SDL_RenderDrawLine(g_ren, g_rect_config_fields[i].x + 3 + cw, g_rect_config_fields[i].y + 2,
                                  g_rect_config_fields[i].x + 3 + cw, g_rect_config_fields[i].y + 18);
            }
        }
        y += row_h;
    }

    /* Buttons right-aligned, minimal gap above */
    g_rect_config_save.x = WIN_W_CONFIG - PAD - 56;
    g_rect_config_save.y = y + 4;
    g_rect_config_save.w = 56;
    g_rect_config_save.h = 22;
    g_rect_config_close.x = g_rect_config_save.x - 6 - 56;
    g_rect_config_close.y = y + 4;
    g_rect_config_close.w = 56;
    g_rect_config_close.h = 22;

    SDL_SetRenderDrawColor(g_ren, 60, 60, 64, 255);
    SDL_RenderFillRect(g_ren, &g_rect_config_close);
    SDL_RenderFillRect(g_ren, &g_rect_config_save);
    SDL_SetRenderDrawColor(g_ren, 90, 90, 95, 255);
    SDL_RenderDrawRect(g_ren, &g_rect_config_close);
    SDL_RenderDrawRect(g_ren, &g_rect_config_save);
    draw_text("Close", g_rect_config_close.x + 14, g_rect_config_close.y + 4, g_font_small, fg);
    draw_text("Save",  g_rect_config_save.x  + 18, g_rect_config_save.y  + 4, g_font_small, fg);
}

static int hit_rect(int x, int y, const SDL_Rect *r) {
    return x >= r->x && x < r->x + r->w && y >= r->y && y < r->y + r->h;
}

/* Set main screen button rects so they are valid before first draw (fixes first-click / Stop) */
static void init_main_screen_button_rects(void) {
    int total_w = 3 * BTN_W + 2 * BTN_GAP;
    int row3_x = (WIN_W_MAIN - total_w) / 2;
    int row3_y = PAD + 44;
    g_rect_start.x = row3_x;
    g_rect_start.y = row3_y;
    g_rect_start.w = BTN_W;
    g_rect_start.h = BTN_H;
    g_rect_stop.x  = row3_x + BTN_W + BTN_GAP;
    g_rect_stop.y  = row3_y;
    g_rect_stop.w  = BTN_W;
    g_rect_stop.h  = BTN_H;
    g_rect_conf.x  = row3_x + 2 * (BTN_W + BTN_GAP);
    g_rect_conf.y  = row3_y;
    g_rect_conf.w  = BTN_W;
    g_rect_conf.h  = BTN_H;
}

static void main_screen_click(int x, int y) {
    if (hit_rect(x, y, &g_rect_conf)) {
        config_bufs_from_config();
        g_screen = SCREEN_CONFIG;
        g_config_focus = -1;
        g_show_password = 0;
        g_show_secret = 0;
        SDL_SetWindowSize(g_win, WIN_W_CONFIG, WIN_H_CONFIG);
        SDL_SetWindowTitle(g_win, CONFIG_TITLE);
        return;
    }
    if (hit_rect(x, y, &g_rect_start)) {
        g_start_time = time(NULL);
    }
    if (hit_rect(x, y, &g_rect_stop)) {
        g_stop_time = time(NULL);
        if (g_start_time == 0) return;  /* nothing to submit */

        PunchThreadData *p = (PunchThreadData *)calloc(1, sizeof(PunchThreadData));
        if (p) {
            p->start_time = g_start_time;
            p->stop_time = g_stop_time;
            pthread_mutex_lock(&g_config_mutex);
            snprintf(p->employee_id, sizeof(p->employee_id), "%s", g_config.employee_id ? g_config.employee_id : "");
            snprintf(p->username, sizeof(p->username), "%s", g_config.username ? g_config.username : "");
            snprintf(p->base_url, sizeof(p->base_url), "%s", g_config.base_url ? g_config.base_url : "");
            snprintf(p->client_id, sizeof(p->client_id), "%s", g_config.client_id ? g_config.client_id : "");
            snprintf(p->client_secret, sizeof(p->client_secret), "%s", g_config.client_secret ? g_config.client_secret : "");
            snprintf(p->password, sizeof(p->password), "%s", g_config.password ? g_config.password : "");
            snprintf(p->type, sizeof(p->type), "%s", g_config.type ? g_config.type : "password");
            pthread_mutex_unlock(&g_config_mutex);

            pthread_t th;
            if (pthread_create(&th, NULL, submit_attendance_thread, p) == 0) {
                pthread_detach(th);
                /* Reset timer so elapsed and display show 00:00:00 until next Start */
                g_start_time = 0;
                g_stop_time = 0;
            } else
                free(p);
        }
    }
}

static void config_screen_click(int x, int y) {
    int i;
    if (hit_rect(x, y, &g_rect_show_password)) {
        g_show_password = g_show_password ? 0 : 1;
        return;
    }
    if (hit_rect(x, y, &g_rect_show_secret)) {
        g_show_secret = g_show_secret ? 0 : 1;
        return;
    }
    for (i = 0; i < NUM_CONFIG_FIELDS; i++) {
        if (hit_rect(x, y, &g_rect_config_fields[i])) {
            g_config_focus = i;
            SDL_StartTextInput();
            return;
        }
    }
    g_config_focus = -1;
    SDL_StopTextInput();

    if (hit_rect(x, y, &g_rect_config_close)) {
        g_screen = SCREEN_MAIN;
        SDL_SetWindowSize(g_win, WIN_W_MAIN, WIN_H_MAIN);
        SDL_SetWindowTitle(g_win, APP_TITLE);
        return;
    }
    if (hit_rect(x, y, &g_rect_config_save)) {
        config_from_bufs();
        if (save_config(&g_config) == 0) {
            g_screen = SCREEN_MAIN;
            SDL_SetWindowSize(g_win, WIN_W_MAIN, WIN_H_MAIN);
            SDL_SetWindowTitle(g_win, APP_TITLE);
        }
    }
}

static void handle_text_input(const char *text) {
    if (g_config_focus < 0 || g_config_focus >= NUM_CONFIG_FIELDS) return;
    size_t len = strnlen(g_config_bufs[g_config_focus], MAX_FIELD_LEN - 1);
    while (*text) {
        if (len < MAX_FIELD_LEN - 1) {
            g_config_bufs[g_config_focus][len++] = *text;
            g_config_bufs[g_config_focus][len] = '\0';
        }
        text++;
    }
}

static void handle_keydown(SDL_Keycode key, Uint16 mod) {
    if (g_config_focus < 0 || g_config_focus >= NUM_CONFIG_FIELDS) return;
    size_t len = strnlen(g_config_bufs[g_config_focus], MAX_FIELD_LEN);
    if (key == SDLK_BACKSPACE && len > 0) {
        g_config_bufs[g_config_focus][len - 1] = '\0';
        return;
    }
    /* Copy: Ctrl+C */
    if ((mod & KMOD_CTRL) && key == SDLK_c) {
        if (g_config_bufs[g_config_focus][0])
            SDL_SetClipboardText(g_config_bufs[g_config_focus]);
        return;
    }
    /* Paste: Ctrl+V */
    if ((mod & KMOD_CTRL) && key == SDLK_v) {
        char *clip = SDL_GetClipboardText();
        if (clip) {
            char *p = clip;
            while (*p && len < MAX_FIELD_LEN - 1) {
                g_config_bufs[g_config_focus][len++] = *p++;
                g_config_bufs[g_config_focus][len] = '\0';
            }
            SDL_free(clip);
        }
        return;
    }
}

int main(int argc, char *argv[]) {
    (void)argc;
    (void)argv;

    if (orangehrm_client_init() != 0) {
        write_log("Failed to init OrangeHRM client");
        return -1;
    }

    pthread_mutex_lock(&g_config_mutex);
    if (load_config(&g_config) != 0) {
        memset(&g_config, 0, sizeof(Config));
        g_config.type = strdup("password");
    }
    pthread_mutex_unlock(&g_config_mutex);

    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_TIMER) != 0) {
        char buf[128];
        snprintf(buf, sizeof(buf), "SDL_Init: %s", SDL_GetError());
        write_log(buf);
        orangehrm_client_cleanup();
        return -1;
    }
    if (TTF_Init() != 0) {
        char buf[128];
        snprintf(buf, sizeof(buf), "TTF_Init: %s", TTF_GetError());
        write_log(buf);
        SDL_Quit();
        orangehrm_client_cleanup();
        return -1;
    }

    g_win = SDL_CreateWindow(APP_TITLE, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                             WIN_W_MAIN, WIN_H_MAIN,
                             SDL_WINDOW_SHOWN | SDL_WINDOW_ALWAYS_ON_TOP);
    if (!g_win) {
        char buf[128];
        snprintf(buf, sizeof(buf), "SDL_CreateWindow: %s", SDL_GetError());
        write_log(buf);
        TTF_Quit();
        SDL_Quit();
        orangehrm_client_cleanup();
        return -1;
    }
#ifdef USE_SDL_IMAGE
    if ((IMG_Init(IMG_INIT_PNG) & IMG_INIT_PNG) == IMG_INIT_PNG) {
        const char *paths[] = { "assets/icon.png", "build/assets/icon.png", "../assets/icon.png" };
        SDL_Surface *icon = NULL;
        for (size_t p = 0; p < sizeof(paths) / sizeof(paths[0]) && !icon; p++)
            icon = IMG_Load(paths[p]);
        if (icon) {
            SDL_SetWindowIcon(g_win, icon);
            SDL_FreeSurface(icon);
        }
    }
#endif
    g_ren = SDL_CreateRenderer(g_win, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    if (!g_ren) {
        SDL_DestroyWindow(g_win);
#ifdef USE_SDL_IMAGE
        IMG_Quit();
#endif
        TTF_Quit();
        SDL_Quit();
        orangehrm_client_cleanup();
        return -1;
    }

    g_font_big    = TTF_OpenFont("/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf", FONT_SIZE_BIG);
    g_font_normal = TTF_OpenFont("/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf", FONT_SIZE_NORMAL);
    g_font_small  = TTF_OpenFont("/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf", FONT_SIZE_SMALL);
    if (!g_font_big) g_font_big = TTF_OpenFont("/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf", FONT_SIZE_BIG);
    if (!g_font_normal) g_font_normal = TTF_OpenFont("/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf", FONT_SIZE_NORMAL);
    if (!g_font_small) g_font_small = TTF_OpenFont("/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf", FONT_SIZE_SMALL);
    if (!g_font_big || !g_font_normal || !g_font_small) {
        write_log("Could not open fonts. Install dejavu-fonts or liberation-fonts.");
        if (g_font_big) TTF_CloseFont(g_font_big);
        if (g_font_normal) TTF_CloseFont(g_font_normal);
        if (g_font_small) TTF_CloseFont(g_font_small);
        SDL_DestroyRenderer(g_ren);
        SDL_DestroyWindow(g_win);
#ifdef USE_SDL_IMAGE
        IMG_Quit();
#endif
        TTF_Quit();
        SDL_Quit();
        orangehrm_client_cleanup();
        return -1;
    }

    memset(g_config_bufs, 0, sizeof(g_config_bufs));
    config_bufs_from_config();
    init_main_screen_button_rects();

    SDL_bool quit = SDL_FALSE;
    while (!quit) {
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_QUIT) quit = SDL_TRUE;
            else if (e.type == SDL_MOUSEBUTTONDOWN && e.button.button == SDL_BUTTON_LEFT) {
                if (g_screen == SCREEN_MAIN) main_screen_click(e.button.x, e.button.y);
                else config_screen_click(e.button.x, e.button.y);
            } else if (e.type == SDL_TEXTINPUT) {
                handle_text_input(e.text.text);
            } else if (e.type == SDL_KEYDOWN) {
                if (e.key.keysym.sym == SDLK_ESCAPE) {
                    if (g_screen == SCREEN_CONFIG) {
                        g_screen = SCREEN_MAIN;
                        SDL_SetWindowSize(g_win, WIN_W_MAIN, WIN_H_MAIN);
                        SDL_SetWindowTitle(g_win, APP_TITLE);
                        SDL_StopTextInput();
                        g_config_focus = -1;
                    }
                } else {
                    handle_keydown(e.key.keysym.sym, (Uint16)SDL_GetModState());
                }
            }
        }

        g_config_cursor_blink++;
        if (g_screen == SCREEN_MAIN) draw_main_screen();
        else draw_config_screen();
        SDL_RenderPresent(g_ren);
        SDL_Delay(50);
    }

    TTF_CloseFont(g_font_big);
    TTF_CloseFont(g_font_normal);
    TTF_CloseFont(g_font_small);
    SDL_DestroyRenderer(g_ren);
    SDL_DestroyWindow(g_win);
#ifdef USE_SDL_IMAGE
    IMG_Quit();
#endif
    TTF_Quit();
    SDL_Quit();

    pthread_mutex_lock(&g_config_mutex);
    config_free(&g_config);
    pthread_mutex_unlock(&g_config_mutex);
    pthread_mutex_destroy(&g_config_mutex);
    orangehrm_client_cleanup();
    return 0;
}
