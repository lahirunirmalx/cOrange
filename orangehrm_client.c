#include "orangehrm_client.h"
#include <curl/curl.h>
#include <errno.h>
#include <json-c/json.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define TOKEN_URL "/oauth/issueToken"
#define API_URL "/api/v1/"
#define APP_LOG_FILE "application.log"

/* Append a line to application.log with timestamp */
static void log_append(const char *line) {
    FILE *f = fopen(APP_LOG_FILE, "a");
    if (f) {
        time_t t = time(NULL);
        char tb[32];
        struct tm *tm_info = localtime(&t);
        if (tm_info)
            strftime(tb, sizeof(tb), "%Y-%m-%d %H:%M:%S", tm_info);
        else
            tb[0] = '\0';
        fprintf(f, "[%s] %s\n", tb, line);
        fclose(f);
    }
}

/* Log curl request (method, URL, optional body) to application.log */
static void log_curl_request(const char *method, const char *url, const char *body_redacted) {
    char buf[512];
    snprintf(buf, sizeof(buf), "CURL request: %s %s", method, url);
    log_append(buf);
    if (body_redacted && body_redacted[0]) {
        char body_buf[4096];
        size_t len = strlen(body_redacted);
        if (len >= sizeof(body_buf) - 32)
            snprintf(body_buf, sizeof(body_buf), "%.*s... [truncated]", (int)(sizeof(body_buf) - 40), body_redacted);
        else
            snprintf(body_buf, sizeof(body_buf), "CURL request body: %s", body_redacted);
        log_append(body_buf);
    }
}

/* Append curl response to application.log only */
static void log_curl_response(const char *context, const ResponseBuffer *resp) {
    const char *body = (resp && resp->buffer) ? resp->buffer : "(null)";
    FILE *f = fopen(APP_LOG_FILE, "a");
    if (f) {
        time_t t = time(NULL);
        char tb[32];
        struct tm *tm_info = localtime(&t);
        if (tm_info)
            strftime(tb, sizeof(tb), "%Y-%m-%d %H:%M:%S", tm_info);
        else
            tb[0] = '\0';
        fprintf(f, "[%s] CURL %s response:\n%s\n", tb, context, body);
        fclose(f);
    }
}
#define ENC_PREFIX "enc:"
#define ENC_PREFIX_LEN 4
#define CONFIG_CRYPTO_KEY "cOrangeConfigKey"
#define CONFIG_CRYPTO_KEY_LEN 17

/* Global initialization flag */
static int g_initialized = 0;

/**
 * Initialize the OrangeHRM client
 * Must be called once at program startup before any API calls
 */
int orangehrm_client_init(void) {
    if (g_initialized) {
        return 0;  /* Already initialized */
    }
    
    CURLcode res = curl_global_init(CURL_GLOBAL_DEFAULT);
    if (res != CURLE_OK) {
        char buf[128];
        snprintf(buf, sizeof(buf), "curl_global_init failed: %s", curl_easy_strerror(res));
        log_append(buf);
        return -1;
    }
    
    g_initialized = 1;
    return 0;
}

/**
 * Cleanup the OrangeHRM client
 * Must be called once at program shutdown
 */
void orangehrm_client_cleanup(void) {
    if (g_initialized) {
        curl_global_cleanup();
        g_initialized = 0;
    }
}

/**
 * Initialize a response buffer with given capacity
 */
int response_buffer_init(ResponseBuffer *resp, size_t capacity) {
    if (resp == NULL || capacity == 0) {
        return -1;
    }
    
    resp->buffer = (char *)calloc(capacity, sizeof(char));
    if (resp->buffer == NULL) {
        log_append("Failed to allocate response buffer");
        return -1;
    }
    
    resp->size = 0;
    resp->capacity = capacity;
    return 0;
}

/**
 * Free a response buffer
 */
void response_buffer_free(ResponseBuffer *resp) {
    if (resp != NULL) {
        free(resp->buffer);
        resp->buffer = NULL;
        resp->size = 0;
        resp->capacity = 0;
    }
}

/**
 * Safe write callback for CURL responses
 * Prevents buffer overflow by checking capacity
 */
size_t write_callback(void *ptr, size_t size, size_t nmemb, void *userdata) {
    size_t realsize = size * nmemb;
    ResponseBuffer *resp = (ResponseBuffer *)userdata;
    
    if (resp == NULL || resp->buffer == NULL) {
        return 0;
    }
    
    /* Check if we have enough space (keep 1 byte for null terminator) */
    if (resp->size + realsize + 1 > resp->capacity) {
        char buf[128];
        snprintf(buf, sizeof(buf), "Response buffer overflow prevented (size: %zu, capacity: %zu)",
                resp->size + realsize, resp->capacity);
        log_append(buf);
        return 0;  /* Signal error to curl */
    }
    
    memcpy(resp->buffer + resp->size, ptr, realsize);
    resp->size += realsize;
    resp->buffer[resp->size] = '\0';  /* Null terminate */
    
    return realsize;
}

/**
 * Free all memory allocated for config structure
 */
void config_free(Config *config) {
    if (config == NULL) {
        return;
    }
    
    free(config->base_url);
    free(config->username);
    free(config->password);
    free(config->employee_id);
    free(config->client_id);
    free(config->client_secret);
    free(config->access_token);
    free(config->refresh_token);
    free(config->type);
    
    /* Zero out for safety */
    memset(config, 0, sizeof(Config));
}

/**
 * Helper function to safely get and duplicate a string from JSON
 * Returns NULL on failure
 */
static char* json_get_string_dup(struct json_object *json, const char *key, int required) {
    struct json_object *obj = NULL;
    
    if (!json_object_object_get_ex(json, key, &obj)) {
        if (required) {
            char buf[128];
            snprintf(buf, sizeof(buf), "Missing required field '%s' in config", key);
            log_append(buf);
        }
        return NULL;
    }
    
    const char *value = json_object_get_string(obj);
    if (value == NULL) {
        if (required) {
            char buf[128];
            snprintf(buf, sizeof(buf), "Field '%s' is null in config", key);
            log_append(buf);
        }
        return NULL;
    }
    
    char *dup = strdup(value);
    if (dup == NULL) {
        char buf[128];
        snprintf(buf, sizeof(buf), "Memory allocation failed for field '%s'", key);
        log_append(buf);
    }
    
    return dup;
}

/* --- Simple obfuscation for password/client_secret in config file --- */
static const char b64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

static void xor_crypt(char *data, size_t len) {
    size_t i;
    for (i = 0; i < len; i++) {
        data[i] ^= CONFIG_CRYPTO_KEY[i % CONFIG_CRYPTO_KEY_LEN];
    }
}

static size_t base64_encode(const unsigned char *in, size_t inlen, char *out, size_t outcap) {
    size_t i, j = 0;
    if (outcap < 4 * ((inlen + 2) / 3)) return 0;
    for (i = 0; i < inlen; i += 3) {
        unsigned int v = (unsigned int)in[i] << 16;
        if (i + 1 < inlen) v |= (unsigned int)in[i + 1] << 8;
        if (i + 2 < inlen) v |= (unsigned int)in[i + 2];
        out[j++] = b64[(v >> 18) & 63];
        out[j++] = b64[(v >> 12) & 63];
        out[j++] = (i + 1 < inlen) ? b64[(v >> 6) & 63] : '=';
        out[j++] = (i + 2 < inlen) ? b64[v & 63] : '=';
    }
    out[j] = '\0';
    return j;
}

static int b64_char_to_val(char c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

static size_t base64_decode(const char *in, unsigned char *out, size_t outcap) {
    size_t inlen = strlen(in), i, j = 0;
    /* Do not strip padding: we must process the last group to get all bytes */
    if (inlen == 0 || inlen % 4 != 0) return 0;
    if (outcap < (inlen / 4) * 3 + 1) return 0;
    for (i = 0; i + 4 <= inlen; i += 4) {
        int a = b64_char_to_val(in[i]), b = b64_char_to_val(in[i + 1]);
        int c = (in[i + 2] == '=') ? 0 : b64_char_to_val(in[i + 2]);
        int d = (in[i + 3] == '=') ? 0 : b64_char_to_val(in[i + 3]);
        if (a < 0 || b < 0) return 0;
        if (c < 0) c = 0;
        if (d < 0) d = 0;
        unsigned int v = (a << 18) | (b << 12) | (c << 6) | d;
        out[j++] = (unsigned char)(v >> 16);
        /* Second byte only when we have 2+ data chars (no padding at pos 2); third only when 3 data chars */
        if (in[i + 2] != '=') out[j++] = (unsigned char)(v >> 8);
        if (in[i + 3] != '=') out[j++] = (unsigned char)v;
    }
    return j;
}

#define DECRYPTED_FIELD_MAX 1000  /* max length for decrypted password/client_secret */

/* Decrypt value if it starts with ENC_PREFIX; otherwise return strdup. Caller frees. Never returns encrypted string. */
static char *decrypt_if_encrypted(const char *value) {
    char *plain;
    unsigned char *dec;
    size_t len, declen, outcap;
    if (value == NULL) return NULL;
    if (strncmp(value, ENC_PREFIX, ENC_PREFIX_LEN) != 0) return strdup(value);
    value += ENC_PREFIX_LEN;
    len = strlen(value);
    outcap = (len / 4) * 3 + 2;
    if (outcap > DECRYPTED_FIELD_MAX + 1) outcap = DECRYPTED_FIELD_MAX + 1;
    dec = (unsigned char *)malloc(outcap);
    if (dec == NULL) return NULL;
    declen = base64_decode(value, dec, outcap);
    if (declen == 0) { free(dec); return NULL; }  /* do not return encrypted string */
    dec[declen] = '\0';
    xor_crypt((char *)dec, declen);
    plain = strdup((char *)dec);
    free(dec);
    return plain;
}

/* Encrypt value: xor then base64, prefix with ENC_PREFIX. Caller frees. */
static char *encrypt_value(const char *value) {
    char *copy, *b64out;
    size_t len, b64len;
    if (value == NULL || value[0] == '\0') {
        char *enc = (char *)malloc(ENC_PREFIX_LEN + 1);
        if (enc) {
            memcpy(enc, ENC_PREFIX, ENC_PREFIX_LEN);
            enc[ENC_PREFIX_LEN] = '\0';
        }
        return enc;
    }
    copy = strdup(value);
    if (copy == NULL) return NULL;
    len = strlen(copy);
    xor_crypt(copy, len);
    b64out = (char *)malloc(ENC_PREFIX_LEN + 4 * ((len + 2) / 3) + 1);
    if (b64out == NULL) { free(copy); return NULL; }
    memcpy(b64out, ENC_PREFIX, ENC_PREFIX_LEN);
    b64len = base64_encode((unsigned char *)copy, len, b64out + ENC_PREFIX_LEN, 4 * ((len + 2) / 3) + 1);
    free(copy);
    if (b64len == 0) { free(b64out); return NULL; }
    b64out[ENC_PREFIX_LEN + b64len] = '\0';
    return b64out;
}

/**
 * Load configuration from config.json file
 */
int load_config(Config *config) {
    FILE *file = NULL;
    struct json_object *parsed_json = NULL;
    int result = -1;
    
    if (config == NULL) {
        log_append("Config pointer is NULL");
        return -1;
    }
    
    /* Initialize config to zeros */
    memset(config, 0, sizeof(Config));
    
    file = fopen(CONFIG_FILE, "r");
    if (!file) {
        char buf[128];
        snprintf(buf, sizeof(buf), "Failed to open config file: %s", strerror(errno));
        log_append(buf);
        return -1;
    }

    /* Read file contents */
    char buffer[4096];
    memset(buffer, 0, sizeof(buffer));
    size_t bytes_read = fread(buffer, 1, sizeof(buffer) - 1, file);
    fclose(file);
    file = NULL;
    
    if (bytes_read == 0) {
        log_append("Config file is empty or read failed");
        return -1;
    }

    /* Parse JSON */
    parsed_json = json_tokener_parse(buffer);
    if (parsed_json == NULL) {
        log_append("Failed to parse config JSON");
        return -1;
    }
    
    /* Extract required fields */
    config->base_url = json_get_string_dup(parsed_json, "base_url", 1);
    if (config->base_url == NULL) goto cleanup;
    
    config->client_id = json_get_string_dup(parsed_json, "client_id", 1);
    if (config->client_id == NULL) goto cleanup;
    
    {
        char *raw = json_get_string_dup(parsed_json, "client_secret", 1);
        if (raw == NULL) goto cleanup;
        config->client_secret = decrypt_if_encrypted(raw);
        free(raw);
        if (config->client_secret == NULL) goto cleanup;
    }
    
    config->type = json_get_string_dup(parsed_json, "type", 1);
    if (config->type == NULL) goto cleanup;
    
    /* Extract optional fields (username/password for password grant) */
    config->username = json_get_string_dup(parsed_json, "username", 0);
    {
        char *raw = json_get_string_dup(parsed_json, "password", 0);
        config->password = decrypt_if_encrypted(raw);
        free(raw);
    }
    config->employee_id = json_get_string_dup(parsed_json, "employee_id", 0);
    
    /* Validate grant type has required fields */
    if (strcmp(config->type, "password") == 0) {
        if (config->username == NULL || config->password == NULL) {
            log_append("Password grant type requires 'username' and 'password' fields");
            goto cleanup;
        }
    }
    
    /* Initialize token fields to NULL */
    config->access_token = NULL;
    config->refresh_token = NULL;
    
    result = 0;  /* Success */

cleanup:
    if (parsed_json != NULL) {
        json_object_put(parsed_json);
    }
    
    if (result != 0) {
        config_free(config);
    }
    
    return result;
}

/**
 * Save configuration to config.json; encrypts password and client_secret
 */
int save_config(const Config *config) {
    FILE *file = NULL;
    struct json_object *root = NULL;
    char *enc_pw = NULL, *enc_secret = NULL;
    int result = -1;

    if (config == NULL || config->base_url == NULL || config->client_id == NULL) {
        log_append("save_config: invalid config or missing required fields");
        return -1;
    }

    root = json_object_new_object();
    if (root == NULL) goto cleanup;

    json_object_object_add(root, "base_url", json_object_new_string(config->base_url));
    json_object_object_add(root, "username", json_object_new_string(config->username ? config->username : ""));
    enc_pw = encrypt_value(config->password ? config->password : "");
    if (enc_pw) {
        json_object_object_add(root, "password", json_object_new_string(enc_pw));
        free(enc_pw);
        enc_pw = NULL;
    } else {
        json_object_object_add(root, "password", json_object_new_string(""));
    }
    json_object_object_add(root, "employee_id", json_object_new_string(config->employee_id ? config->employee_id : ""));
    json_object_object_add(root, "client_id", json_object_new_string(config->client_id));
    enc_secret = encrypt_value(config->client_secret ? config->client_secret : "");
    if (enc_secret) {
        json_object_object_add(root, "client_secret", json_object_new_string(enc_secret));
        free(enc_secret);
        enc_secret = NULL;
    } else {
        json_object_object_add(root, "client_secret", json_object_new_string(""));
    }
    json_object_object_add(root, "type", json_object_new_string("password"));

    file = fopen(CONFIG_FILE, "w");
    if (file == NULL) {
        char buf[128];
        snprintf(buf, sizeof(buf), "Failed to open config file for write: %s", strerror(errno));
        log_append(buf);
        goto cleanup;
    }
    fprintf(file, "%s\n", json_object_to_json_string_ext(root, JSON_C_TO_STRING_PRETTY));
    fclose(file);
    file = NULL;
    result = 0;

cleanup:
    if (enc_pw) free(enc_pw);
    if (enc_secret) free(enc_secret);
    if (root) json_object_put(root);
    if (file) fclose(file);
    return result;
}

/**
 * Obtain an access token using OAuth2
 */
#define POST_BODY_MAX 2048  /* token POST body; must fit grant_type + client_id + client_secret + username + password */

int get_token(Config *config) {
    char post_data[POST_BODY_MAX];
    ResponseBuffer resp;
    CURL *curl = NULL;
    struct curl_slist *headers = NULL;
    int result = -1;
    
    if (config == NULL) {
        log_append("Config is NULL");
        return -1;
    }
    
    /* Initialize response buffer */
    if (response_buffer_init(&resp, MAX_RESPONSE_SIZE) != 0) {
        return -1;
    }
    
    /* Use decrypted values for API: JSON may store encrypted password/client_secret */
    const char *pw = config->password ? config->password : "";
    const char *sec = config->client_secret ? config->client_secret : "";
    char *pw_plain = NULL;
    char *sec_plain = NULL;
    if (config->password && strncmp(config->password, ENC_PREFIX, ENC_PREFIX_LEN) == 0) {
        pw_plain = decrypt_if_encrypted(config->password);
        if (pw_plain) pw = pw_plain;
    }
    if (config->client_secret && strncmp(config->client_secret, ENC_PREFIX, ENC_PREFIX_LEN) == 0) {
        sec_plain = decrypt_if_encrypted(config->client_secret);
        if (sec_plain) sec = sec_plain;
    }

    /* Build POST form body: same format as working curl - application/x-www-form-urlencoded */
    if (strcmp(config->type, "client_credentials") == 0) {
        snprintf(post_data, sizeof(post_data),
                 "grant_type=client_credentials&client_id=%s&client_secret=%s",
                 config->client_id ? config->client_id : "", sec);
    }
    else if (strcmp(config->type, "password") == 0) {
        snprintf(post_data, sizeof(post_data),
                 "grant_type=password&client_id=%s&client_secret=%s&username=%s&password=%s",
                 config->client_id ? config->client_id : "",
                 sec,
                 config->username ? config->username : "",
                 pw);
    }
    else {
        if (pw_plain) free(pw_plain);
        if (sec_plain) free(sec_plain);
        char buf[64];
        snprintf(buf, sizeof(buf), "Invalid grant type: %s", config->type ? config->type : "(null)");
        log_append(buf);
        goto cleanup;
    }
    if (pw_plain) free(pw_plain);
    if (sec_plain) free(sec_plain);

    curl = curl_easy_init();
    if (!curl) {
        log_append("Failed to initialize CURL");
        goto cleanup;
    }

    /* Set up headers */
    headers = curl_slist_append(headers, "Content-Type: application/x-www-form-urlencoded");
    if (headers == NULL) {
        log_append("Failed to create headers");
        goto cleanup;
    }

    /* Build full URL */
    char full_url[MAX_URL_SIZE];
    snprintf(full_url, sizeof(full_url), "%s%s", config->base_url, TOKEN_URL);

    log_curl_request("POST", full_url, "[credentials]");

    curl_easy_setopt(curl, CURLOPT_URL, full_url);
    curl_easy_setopt(curl, CURLOPT_CUSTOMREQUEST, "POST");
    curl_easy_setopt(curl, CURLOPT_POSTFIELDS, post_data);
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, write_callback);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &resp);

    /* Perform the request */
    CURLcode res = curl_easy_perform(curl);
    if (res != CURLE_OK) {
        char buf[128];
        snprintf(buf, sizeof(buf), "Token request failed: %s", curl_easy_strerror(res));
        log_append(buf);
        goto cleanup;
    }
    log_curl_response("Token", &resp);

    /* Parse response */
    struct json_object *parsed_json = json_tokener_parse(resp.buffer);
    if (parsed_json == NULL) {
        log_append("Error parsing token response JSON");
        goto cleanup;
    }

    struct json_object *access_token_obj;
    if (!json_object_object_get_ex(parsed_json, "access_token", &access_token_obj)) {
        char buf[256];
        struct json_object *err_obj, *err_desc_obj;
        if (json_object_object_get_ex(parsed_json, "error", &err_obj)) {
            const char *err = json_object_get_string(err_obj);
            const char *desc = NULL;
            if (json_object_object_get_ex(parsed_json, "error_description", &err_desc_obj))
                desc = json_object_get_string(err_desc_obj);
            snprintf(buf, sizeof(buf), "Token error: %s%s%s", err ? err : "unknown",
                     desc ? " - " : "", desc ? desc : "");
        } else {
            snprintf(buf, sizeof(buf), "Error: access_token not found in response");
        }
        log_append(buf);
        json_object_put(parsed_json);
        goto cleanup;
    }

    /* Store access token */
    const char *access_token = json_object_get_string(access_token_obj);
    if (access_token == NULL) {
        log_append("Error: access_token is null");
        json_object_put(parsed_json);
        goto cleanup;
    }
    
    /* Free old token if exists */
    free(config->access_token);
    config->access_token = strdup(access_token);
    
    if (config->access_token == NULL) {
        log_append("Failed to allocate memory for access token");
        json_object_put(parsed_json);
        goto cleanup;
    }

    json_object_put(parsed_json);
    result = 0;  /* Success */

cleanup:
    if (curl) {
        curl_easy_cleanup(curl);
    }
    if (headers) {
        curl_slist_free_all(headers);
    }
    response_buffer_free(&resp);
    
    return result;
}

/* Wrapper functions for different HTTP methods */
int post_request(const char *url, const char *data, Config *config, ResponseBuffer *resp) {
    return api_request(url, "POST", data, config, resp);
}

int get_request(const char *url, Config *config, ResponseBuffer *resp) {
    return api_request(url, "GET", NULL, config, resp);
}

int put_request(const char *url, const char *data, Config *config, ResponseBuffer *resp) {
    return api_request(url, "PUT", data, config, resp);
}

int patch_request(const char *url, const char *data, Config *config, ResponseBuffer *resp) {
    return api_request(url, "PATCH", data, config, resp);
}

int delete_request(const char *url, Config *config, ResponseBuffer *resp) {
    return api_request(url, "DELETE", NULL, config, resp);
}

/**
 * General function for sending API requests
 */
int api_request(const char *url, const char *method, const char *data, Config *config, ResponseBuffer *resp) {
    CURL *curl = NULL;
    struct curl_slist *headers = NULL;
    int result = -1;
    
    if (url == NULL || method == NULL || config == NULL || resp == NULL) {
        log_append("Invalid parameters for api_request");
        return -1;
    }
    
    if (config->access_token == NULL) {
        log_append("No access token available. Call get_token first.");
        return -1;
    }
    
    /* Reset response buffer */
    resp->size = 0;
    if (resp->buffer != NULL) {
        resp->buffer[0] = '\0';
    }
    
    /* Build full URL */
    char full_url[MAX_URL_SIZE];
    snprintf(full_url, sizeof(full_url), "%s%s", config->base_url, url);

    log_curl_request(method, full_url, data);

    curl = curl_easy_init();
    if (!curl) {
        log_append("Failed to initialize CURL");
        return -1;
    }

    /* Set up authorization header */
    char auth_header[MAX_HEADER_SIZE];
    snprintf(auth_header, sizeof(auth_header), "Authorization: Bearer %s", config->access_token);
    headers = curl_slist_append(headers, auth_header);
    
    if (headers == NULL) {
        log_append("Failed to create headers");
        goto cleanup;
    }

    curl_easy_setopt(curl, CURLOPT_URL, full_url);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, write_callback);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, resp);

    /* Set request body if provided */
    if (data != NULL) {
        curl_easy_setopt(curl, CURLOPT_POSTFIELDS, data);
        headers = curl_slist_append(headers, "Content-Type: application/json");
    }

    /* Set HTTP method */
    if (strcmp(method, "GET") == 0) {
        curl_easy_setopt(curl, CURLOPT_HTTPGET, 1L);
    } else if (strcmp(method, "POST") == 0) {
        curl_easy_setopt(curl, CURLOPT_POST, 1L);
    } else if (strcmp(method, "PUT") == 0) {
        curl_easy_setopt(curl, CURLOPT_CUSTOMREQUEST, "PUT");
    } else if (strcmp(method, "PATCH") == 0) {
        curl_easy_setopt(curl, CURLOPT_CUSTOMREQUEST, "PATCH");
    } else if (strcmp(method, "DELETE") == 0) {
        curl_easy_setopt(curl, CURLOPT_CUSTOMREQUEST, "DELETE");
    } else {
        char buf[64];
        snprintf(buf, sizeof(buf), "Unknown HTTP method: %s", method);
        log_append(buf);
        goto cleanup;
    }
    
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);

    /* Perform the request */
    CURLcode res = curl_easy_perform(curl);
    if (res != CURLE_OK) {
        char buf[128];
        snprintf(buf, sizeof(buf), "%s request failed: %s", method, curl_easy_strerror(res));
        log_append(buf);
        goto cleanup;
    }
    {
        char ctx[128];
        snprintf(ctx, sizeof(ctx), "%s %s", method, url);
        log_curl_response(ctx, resp);
    }
    result = 0;  /* Success */

cleanup:
    if (curl) {
        curl_easy_cleanup(curl);
    }
    if (headers) {
        curl_slist_free_all(headers);
    }

    return result;
}
