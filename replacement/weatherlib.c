/*
 * Replacement libweatherlib.so.1 for the stock BlackBerry 10 Weather app.
 *
 * Speaks Open-Meteo (JSON over HTTPS) instead of the retired AccuWeather
 * widget XML service, and produces the same JSON QueryResult the app's
 * libweather.so consumes:
 *
 *   search : {"locationList":[{"locationId","city","admin","country",
 *              "countryCode","locale"}...],"locationCount":N}
 *   weather: {"timestamp","unit","units":{},"locationInfo":{...},
 *             "currentConditions":{...},"daily":[...],"hourly":[...],
 *             "links":{...}}
 *
 * The QueryResult is delivered to the app callback as
 *   callback(const char *id, uint32_t q0, uint32_t q1, uint32_t q2,
 *            uint32_t q3, uint32_t q4)
 * where q1=status (0 ok, -1 error), q2=error code, q3=JSON string.
 * The current-location callback has no id: (q0..q4).
 *
 * Built with the BB10 NDK qcc (armle-v7), links libcurl + libslog2.
 */
#include <math.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <time.h>
#include <unistd.h>

#include <curl/curl.h>
#include <location_manager.h>

#define EXPORT __attribute__((visibility("default")))
#define LOCALE_DEFAULT "en_US"

typedef void (*cb_t)(const char *id, uint32_t q0, uint32_t q1, uint32_t q2, uint32_t q3, uint32_t q4);
typedef void (*cb_noid_t)(uint32_t q0, uint32_t q1, uint32_t q2, uint32_t q3, uint32_t q4);

static int g_ready;
static int g_seq;

/* ------------------------------------------------------------------ logging */

static void wlog(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fflush(stderr);
    FILE *f = fopen("/tmp/wl.log", "a");
    if (f) {
        va_start(ap, fmt);
        vfprintf(f, fmt, ap);
        va_end(ap);
        fclose(f);
    }
}

/* --------------------------------------------------------------- JSON parser */

typedef enum { JNULL, JBOOL, JNUM, JSTR, JARR, JOBJ } jtype;

typedef struct jval {
    jtype t;
    double num;
    char *str;
    struct jval **items;
    char **keys;
    int n;
} jval;

typedef struct {
    const char *p;
    int depth;
} jparser;

static jval *jparse_value(jparser *jp);

static void jskip(jparser *jp)
{
    while (*jp->p == ' ' || *jp->p == '\t' || *jp->p == '\n' || *jp->p == '\r')
        jp->p++;
}

static char *parse_string_raw(jparser *jp)
{
    if (*jp->p != '"')
        return NULL;
    jp->p++;
    size_t cap = 32, len = 0;
    char *out = malloc(cap);
    if (!out)
        return NULL;
    while (*jp->p && *jp->p != '"') {
        char c = *jp->p++;
        if (c == '\\') {
            char e = *jp->p++;
            switch (e) {
            case 'n': c = '\n'; break;
            case 't': c = '\t'; break;
            case 'r': c = '\r'; break;
            case 'b': c = '\b'; break;
            case 'f': c = '\f'; break;
            case 'u': {
                unsigned v = 0;
                for (int i = 0; i < 4 && *jp->p; ++i) {
                    char h = *jp->p++;
                    v <<= 4;
                    if (h >= '0' && h <= '9') v |= h - '0';
                    else if (h >= 'a' && h <= 'f') v |= h - 'a' + 10;
                    else if (h >= 'A' && h <= 'F') v |= h - 'A' + 10;
                }
                c = (v < 0x80) ? (char)v : '?';
                break;
            }
            default: c = e; break;
            }
        }
        if (len + 2 > cap) {
            cap *= 2;
            char *n = realloc(out, cap);
            if (!n) { free(out); return NULL; }
            out = n;
        }
        out[len++] = c;
    }
    if (*jp->p == '"')
        jp->p++;
    out[len] = 0;
    return out;
}

static jval *jnew(jtype t)
{
    jval *v = calloc(1, sizeof *v);
    if (v)
        v->t = t;
    return v;
}

static jval *jparse_value(jparser *jp)
{
    if (jp->depth > 64)
        return NULL;
    jskip(jp);
    char c = *jp->p;
    if (c == '{') {
        jp->p++;
        jval *v = jnew(JOBJ);
        if (!v) return NULL;
        jskip(jp);
        while (*jp->p && *jp->p != '}') {
            jskip(jp);
            char *k = parse_string_raw(jp);
            if (!k) break;
            jskip(jp);
            if (*jp->p == ':') jp->p++;
            jval *child = jparse_value(jp);
            v->items = realloc(v->items, sizeof(jval*) * (v->n + 1));
            v->keys = realloc(v->keys, sizeof(char*) * (v->n + 1));
            v->items[v->n] = child;
            v->keys[v->n] = k;
            v->n++;
            jskip(jp);
            if (*jp->p == ',') jp->p++;
        }
        if (*jp->p == '}') jp->p++;
        return v;
    }
    if (c == '[') {
        jp->p++;
        jval *v = jnew(JARR);
        if (!v) return NULL;
        jskip(jp);
        while (*jp->p && *jp->p != ']') {
            jval *child = jparse_value(jp);
            if (!child) break;
            v->items = realloc(v->items, sizeof(jval*) * (v->n + 1));
            v->items[v->n++] = child;
            jskip(jp);
            if (*jp->p == ',') jp->p++;
        }
        if (*jp->p == ']') jp->p++;
        return v;
    }
    if (c == '"') {
        jval *v = jnew(JSTR);
        if (!v) return NULL;
        v->str = parse_string_raw(jp);
        return v;
    }
    if (!strncmp(jp->p, "true", 4)) { jp->p += 4; jval *v = jnew(JBOOL); if (v) v->num = 1; return v; }
    if (!strncmp(jp->p, "false", 5)) { jp->p += 5; jval *v = jnew(JBOOL); return v; }
    if (!strncmp(jp->p, "null", 4)) { jp->p += 4; return jnew(JNULL); }
    if ((c >= '0' && c <= '9') || c == '-') {
        char *end = NULL;
        double d = strtod(jp->p, &end);
        if (end == jp->p) return NULL;
        jp->p = end;
        jval *v = jnew(JNUM);
        if (v) v->num = d;
        return v;
    }
    return NULL;
}

static jval *jget(const jval *o, const char *key)
{
    if (!o || o->t != JOBJ)
        return NULL;
    for (int i = 0; i < o->n; ++i)
        if (!strcmp(o->keys[i], key))
            return o->items[i];
    return NULL;
}

static jval *jidx(const jval *a, int i)
{
    if (!a || a->t != JARR || i < 0 || i >= a->n)
        return NULL;
    return a->items[i];
}

static double jnum(const jval *v, double dflt)
{
    return (v && (v->t == JNUM || v->t == JBOOL)) ? v->num : dflt;
}

static const char *jstr(const jval *v, const char *dflt)
{
    return (v && v->t == JSTR && v->str) ? v->str : dflt;
}

static void jfree(jval *v)
{
    if (!v)
        return;
    for (int i = 0; i < v->n; ++i) {
        jfree(v->items[i]);
        if (v->keys)
            free(v->keys[i]);
    }
    free(v->items);
    free(v->keys);
    free(v->str);
    free(v);
}

/* ------------------------------------------------------------------- buffer */

typedef struct {
    char *p;
    size_t len, cap;
} sbuf;

static void sb_reserve(sbuf *b, size_t extra)
{
    if (b->len + extra + 1 > b->cap) {
        size_t cap = b->cap ? b->cap * 2 : 1024;
        while (cap < b->len + extra + 1)
            cap *= 2;
        b->p = realloc(b->p, cap);
        b->cap = cap;
    }
}

static void sb_printf(sbuf *b, const char *fmt, ...)
{
    va_list ap, ap2;
    va_start(ap, fmt);
    va_copy(ap2, ap);
    int n = vsnprintf(NULL, 0, fmt, ap);
    va_end(ap);
    if (n < 0) { va_end(ap2); return; }
    sb_reserve(b, (size_t)n);
    vsnprintf(b->p + b->len, b->cap - b->len, fmt, ap2);
    va_end(ap2);
    b->len += (size_t)n;
}

static void sb_json_str(sbuf *b, const char *s)
{
    if (!s) { sb_printf(b, "null"); return; }
    sb_printf(b, "\"");
    for (; *s; ++s) {
        unsigned char c = (unsigned char)*s;
        if (c == '"' || c == '\\') sb_printf(b, "\\%c", c);
        else if (c == '\n') sb_printf(b, "\\n");
        else if (c == '\r') sb_printf(b, "\\r");
        else if (c == '\t') sb_printf(b, "\\t");
        else if (c < 0x20) sb_printf(b, "\\u%04x", c);
        else sb_printf(b, "%c", c);
    }
    sb_printf(b, "\"");
}

static char *sb_take(sbuf *b)
{
    if (!b->p) {
        b->p = calloc(1, 1);
        b->cap = 1;
    }
    char *out = strdup(b->p);
    free(b->p);
    b->p = NULL;
    b->len = b->cap = 0;
    return out;
}

/* --------------------------------------------------------------------- HTTP */

typedef struct {
    char *p;
    size_t len, cap;
} httpbuf;

static size_t write_cb(void *ptr, size_t size, size_t nmemb, void *user)
{
    httpbuf *b = user;
    size_t n = size * nmemb;
    if (b->len + n + 1 > b->cap) {
        size_t cap = b->cap ? b->cap : 4096;
        while (cap < b->len + n + 1)
            cap *= 2;
        char *np = realloc(b->p, cap);
        if (!np)
            return 0;
        b->p = np;
        b->cap = cap;
    }
    memcpy(b->p + b->len, ptr, n);
    b->len += n;
    b->p[b->len] = 0;
    return n;
}

static char *g_proxy_user;
static char *g_proxy_pass;

static char *http_get_ua(const char *url, long *status_out, const char *ua)
{
    CURL *c = curl_easy_init();
    httpbuf b = { 0 };
    if (!c)
        return NULL;
    curl_easy_setopt(c, CURLOPT_URL, url);
    if (ua)
        curl_easy_setopt(c, CURLOPT_USERAGENT, ua);
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, write_cb);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, &b);
    curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, 15L);
    curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(c, CURLOPT_SSL_VERIFYPEER, 0L);
    curl_easy_setopt(c, CURLOPT_SSL_VERIFYHOST, 0L);
    if (g_proxy_user && g_proxy_pass) {
        static char cred[256];
        snprintf(cred, sizeof cred, "%s:%s", g_proxy_user, g_proxy_pass);
        curl_easy_setopt(c, CURLOPT_PROXYUSERPWD, cred);
        curl_easy_setopt(c, CURLOPT_PROXYAUTH, CURLAUTH_ANY);
    }
    CURLcode rc = curl_easy_perform(c);
    long status = 0;
    curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &status);
    curl_easy_cleanup(c);
    if (status_out)
        *status_out = status;
    if (rc != CURLE_OK || status != 200) {
        wlog("[wl] http_get %s failed rc=%d status=%ld\n", url, rc, status);
        free(b.p);
        return NULL;
    }
    return b.p;
}

static char *http_get(const char *url, long *status_out)
{
    return http_get_ua(url, status_out, NULL);
}

/* ------------------------------------------------------- location identity */

typedef struct {
    char city[64];
    char admin[64];
    char country[64];
    char cc[8];
} locent;

/* Resolve coordinates to a place name (no API key). The original service
 * returned the city name with each weather response; this is the Open-Meteo
 * era equivalent so locationInfo always carries a real name. */
static int reverse_geocode(double lat, double lon, locent *out)
{
    char url[256];
    snprintf(url, sizeof url,
             "https://api.bigdatacloud.net/data/reverse-geocode-client?latitude=%.4f&longitude=%.4f&localityLanguage=en",
             lat, lon);
    char *body = http_get(url, NULL);
    if (!body)
        return 0;
    jparser jp = { body, 0 };
    jval *root = jparse_value(&jp);
    const char *city = jstr(jget(root, "city"), NULL);
    if (!city || !city[0])
        city = jstr(jget(root, "locality"), "");
    snprintf(out->city, sizeof out->city, "%s", city);
    snprintf(out->admin, sizeof out->admin, "%s", jstr(jget(root, "principalSubdivision"), ""));
    snprintf(out->country, sizeof out->country, "%s", jstr(jget(root, "countryName"), ""));
    snprintf(out->cc, sizeof out->cc, "%s", jstr(jget(root, "countryCode"), ""));
    int ok = out->city[0] != 0;
    jfree(root);
    free(body);
    return ok;
}


/* ------------------------------------------------------------------- data */

static const char *wmo_text(int code)
{
    switch (code) {
    case 0: return "Clear";
    case 1: return "Mainly clear";
    case 2: return "Partly cloudy";
    case 3: return "Overcast";
    case 45: case 48: return "Fog";
    case 51: case 53: case 55: case 56: case 57: return "Drizzle";
    case 61: case 63: case 65: case 66: case 67: return "Rain";
    case 71: case 73: case 75: case 77: return "Snow";
    case 80: case 81: case 82: return "Showers";
    case 85: case 86: return "Snow showers";
    case 95: case 96: case 99: return "Thunderstorm";
    default: return "Unknown";
    }
}

static int wmo_icon(int code, int is_day)
{
    switch (code) {
    case 0: return is_day ? 1 : 33;
    case 1: return is_day ? 2 : 34;
    case 2: return is_day ? 3 : 35;
    case 3: return is_day ? 4 : 38;
    case 45: case 48: return 11;
    case 51: case 53: case 55: case 56: case 57: return is_day ? 12 : 39;
    case 61: case 63: case 65: case 66: case 67: return is_day ? 18 : 40;
    case 71: case 73: case 75: case 77: return 22;
    case 80: case 81: case 82: return is_day ? 12 : 39;
    case 85: case 86: return 22;
    case 95: case 96: case 99: return is_day ? 15 : 41;
    default: return is_day ? 3 : 35;
    }
}

static const char *compass(double deg)
{
    static const char *names[] = { "N", "NNE", "NE", "ENE", "E", "ESE", "SE", "SSE",
                                   "S", "SSW", "SW", "WSW", "W", "WNW", "NW", "NNW" };
    int i = (int)((deg < 0 ? deg + 360 : deg) / 22.5 + 0.5) % 16;
    return names[i];
}

/* Parse "AW&cityId:53.55,-113.46", "cityId:...", or "53.55,-113.46". */
static int parse_coords(const char *loc, double *lat, double *lon)
{
    if (!loc)
        return 0;
    const char *p = strstr(loc, "cityId:");
    if (p)
        p += 7;
    else {
        p = strrchr(loc, ':');
        p = p ? p + 1 : loc;
    }
    char *end = NULL;
    double a = strtod(p, &end);
    if (end == p || *end != ',')
        return 0;
    double b = strtod(end + 1, &end);
    *lat = a;
    *lon = b;
    return 1;
}

/* ISO local time "2026-12-21T08:00" -> epoch, given the zone offset. */
static long iso_epoch(const char *iso, int offset_seconds)
{
    struct tm tm;
    memset(&tm, 0, sizeof tm);
    if (!iso || sscanf(iso, "%d-%d-%dT%d:%d", &tm.tm_year, &tm.tm_mon, &tm.tm_mday,
                      &tm.tm_hour, &tm.tm_min) < 5)
        return 0;
    tm.tm_year -= 1900;
    tm.tm_mon -= 1;
    return (long)timegm(&tm) - offset_seconds;
}

static long date_epoch(const char *date, int offset_seconds)
{
    struct tm tm;
    memset(&tm, 0, sizeof tm);
    if (!date || sscanf(date, "%d-%d-%d", &tm.tm_year, &tm.tm_mon, &tm.tm_mday) < 3)
        return 0;
    tm.tm_year -= 1900;
    tm.tm_mon -= 1;
    return (long)timegm(&tm) - offset_seconds;
}

/* ---------------------------------------------------------------- requests */

typedef struct {
    sbuf locations;      /* locationList entries */
    int count;
} search_state;

static char *build_search_json(const char *query)
{
    char *esc = curl_easy_escape(NULL, query, 0);
    sbuf url = { 0 };
    sb_printf(&url, "https://geocoding-api.open-meteo.com/v1/search?name=%s&count=10&language=en&format=json",
              esc ? esc : "");
    if (esc)
        curl_free(esc);
    char *urlstr = sb_take(&url);
    long status = 0;
    char *body = http_get(urlstr, &status);
    free(urlstr);
    if (!body)
        return NULL;

    jparser jp = { body, 0 };
    jval *root = jparse_value(&jp);
    sbuf out = { 0 };
    sb_printf(&out, "{\"locationList\":[");
    int n = 0;
    jval *results = jget(root, "results");
    if (results && results->t == JARR) {
        for (int i = 0; i < results->n; ++i) {
            jval *r = jidx(results, i);
            double lat = jnum(jget(r, "latitude"), 0);
            double lon = jnum(jget(r, "longitude"), 0);
            char lid[64];
            snprintf(lid, sizeof lid, "AW&cityId:%.4f,%.4f", lat, lon);
            if (n++)
                sb_printf(&out, ",");
            sb_printf(&out, "{\"locationId\":");
            sb_json_str(&out, lid);
            sb_printf(&out, ",\"city\":");
            sb_json_str(&out, jstr(jget(r, "name"), ""));
            sb_printf(&out, ",\"admin\":");
            sb_json_str(&out, jstr(jget(r, "admin1"), ""));
            sb_printf(&out, ",\"country\":");
            sb_json_str(&out, jstr(jget(r, "country"), ""));
            sb_printf(&out, ",\"countryCode\":");
            sb_json_str(&out, jstr(jget(r, "country_code"), ""));
            sb_printf(&out, ",\"locale\":\"" LOCALE_DEFAULT "\"}");
        }
    }
    sb_printf(&out, "],\"locationCount\":%d}", n);
    jfree(root);
    free(body);
    return sb_take(&out);
}

/* ----------------------------------------------------------------- alerts */

static const char *meteoalarm_country(const char *cc)
{
    static const struct { const char *cc, *name; } map[] = {
        { "AT", "austria" }, { "BE", "belgium" }, { "BG", "bulgaria" }, { "CH", "switzerland" },
        { "CY", "cyprus" }, { "CZ", "czechia" }, { "DE", "germany" }, { "DK", "denmark" },
        { "EE", "estonia" }, { "ES", "spain" }, { "FI", "finland" }, { "FR", "france" },
        { "GB", "united kingdom" }, { "GR", "greece" }, { "HR", "croatia" }, { "HU", "hungary" },
        { "IE", "ireland" }, { "IS", "iceland" }, { "IT", "italy" }, { "LT", "lithuania" },
        { "LU", "luxembourg" }, { "LV", "latvia" }, { "MD", "moldova" }, { "ME", "montenegro" },
        { "MK", "north macedonia" }, { "MT", "malta" }, { "NL", "netherlands" }, { "NO", "norway" },
        { "PL", "poland" }, { "PT", "portugal" }, { "RO", "romania" }, { "RS", "serbia" },
        { "SE", "sweden" }, { "SI", "slovenia" }, { "SK", "slovakia" }, { "UA", "ukraine" }
    };
    if (!cc)
        return NULL;
    for (size_t i = 0; i < sizeof map / sizeof map[0]; ++i)
        if (!strcmp(cc, map[i].cc))
            return map[i].name;
    return NULL;
}

static void add_alert(sbuf *alerts, int *n, const char *headline)
{
    if (!headline || !headline[0])
        return;
    if ((*n)++)
        sb_printf(alerts, ",");
    sb_printf(alerts, "{\"headline\":");
    sb_json_str(alerts, headline);
    sb_printf(alerts, "}");
}

/* Append the "alerts" array; returns its size and fills alert_url with the
 * page the alert bar should open. Sources: NWS (US), ECCC (CA), MeteoAlarm (EU). */
static int append_alerts(sbuf *out, double lat, double lon, const char *cc,
                         char *alert_url, size_t alert_url_sz)
{
    sbuf alerts = { 0 };
    int n = 0;
    alert_url[0] = 0;

    if (cc && !strcmp(cc, "US")) {
        char u[256];
        snprintf(u, sizeof u, "https://api.weather.gov/alerts/active?point=%.4f,%.4f", lat, lon);
        char *body = http_get_ua(u, NULL, "weather-bb10-revival/1.0");
        if (body) {
            jparser jp = { body, 0 };
            jval *root = jparse_value(&jp);
            jval *feats = jget(root, "features");
            for (int i = 0; feats && i < feats->n && n < 10; ++i) {
                jval *p = jget(jidx(feats, i), "properties");
                const char *head = jstr(jget(p, "headline"), NULL);
                if (!head || !head[0])
                    head = jstr(jget(p, "event"), "Weather alert");
                add_alert(&alerts, &n, head);
            }
            jfree(root);
            free(body);
        }
        snprintf(alert_url, alert_url_sz, "https://www.weather.gov/");
    } else if (cc && !strcmp(cc, "CA")) {
        char u[256];
        snprintf(u, sizeof u,
                 "https://api.weather.gc.ca/collections/weather-alerts/items?bbox=%.4f,%.4f,%.4f,%.4f&f=json&limit=20",
                 lon - 0.5, lat - 0.3, lon + 0.5, lat + 0.3);
        char *body = http_get(u, NULL);
        if (body) {
            jparser jp = { body, 0 };
            jval *root = jparse_value(&jp);
            jval *feats = jget(root, "features");
            for (int i = 0; feats && i < feats->n && n < 10; ++i) {
                jval *p = jget(jidx(feats, i), "properties");
                const char *name = jstr(jget(p, "alert_name_en"), NULL);
                const char *shortname = jstr(jget(p, "alert_short_name_en"), NULL);
                char buf[192];
                if (shortname && shortname[0] && name && name[0])
                    snprintf(buf, sizeof buf, "%s - %s", shortname, name);
                else
                    snprintf(buf, sizeof buf, "%s", name ? name : (shortname ? shortname : ""));
                add_alert(&alerts, &n, buf);
            }
            jfree(root);
            free(body);
        }
        snprintf(alert_url, alert_url_sz, "https://weather.gc.ca/");
    } else {
        const char *name = meteoalarm_country(cc);
        if (name) {
            char u[256];
            snprintf(u, sizeof u, "https://feeds.meteoalarm.org/api/v1/warnings/feeds-%s", name);
            char *body = http_get(u, NULL);
            if (body) {
                jparser jp = { body, 0 };
                jval *root = jparse_value(&jp);
                jval *warns = jget(root, "warnings");
                for (int i = 0; warns && i < warns->n && n < 10; ++i) {
                    jval *info = jidx(jget(jget(jidx(warns, i), "alert"), "info"), 0);
                    const char *head = jstr(jget(info, "headline"), NULL);
                    if (!head || !head[0])
                        head = jstr(jget(info, "event"), "Weather warning");
                    add_alert(&alerts, &n, head);
                }
                jfree(root);
                free(body);
            }
            snprintf(alert_url, alert_url_sz, "https://www.meteoalarm.org/");
        }
    }

    sb_printf(out, "\"alerts\":[");
    if (alerts.p)
        sb_printf(out, "%s", alerts.p);
    sb_printf(out, "],");
    wlog("[wl] alerts: %d for cc=%s\n", n, cc ? cc : "(none)");
    free(alerts.p);
    return n;
}

static char *build_weather_json_hint(const char *location, int unit, const char *location_id,
                                    const locent *hint)
{
    double lat, lon;
    int have = parse_coords(location, &lat, &lon);
    char *geo_body = NULL;
    locent ident;
    memset(&ident, 0, sizeof ident);

    if (!have) {
        /* a plain city name: resolve it first */
        char *esc = curl_easy_escape(NULL, location ? location : "", 0);
        sbuf gurl = { 0 };
        sb_printf(&gurl, "https://geocoding-api.open-meteo.com/v1/search?name=%s&count=1&language=en&format=json",
                  esc ? esc : "");
        if (esc) curl_free(esc);
        char *g = sb_take(&gurl);
        geo_body = http_get(g, NULL);
        free(g);
        jparser jp = { geo_body, 0 };
        jval *root = geo_body ? jparse_value(&jp) : NULL;
        jval *first = jidx(jget(root, "results"), 0);
        if (first) {
            lat = jnum(jget(first, "latitude"), 0);
            lon = jnum(jget(first, "longitude"), 0);
            have = 1;
            snprintf(ident.city, sizeof ident.city, "%s", jstr(jget(first, "name"), location ? location : ""));
            snprintf(ident.admin, sizeof ident.admin, "%s", jstr(jget(first, "admin1"), ""));
            snprintf(ident.country, sizeof ident.country, "%s", jstr(jget(first, "country"), ""));
            snprintf(ident.cc, sizeof ident.cc, "%s", jstr(jget(first, "country_code"), ""));
        }
        jfree(root);
    }

    sbuf url = { 0 };
    sb_printf(&url, "https://api.open-meteo.com/v1/forecast?latitude=%.4f&longitude=%.4f", lat, lon);
    sb_printf(&url, "&current=temperature_2m,relative_humidity_2m,apparent_temperature,is_day,"
                    "precipitation,weather_code,cloud_cover,pressure_msl,wind_speed_10m,"
                    "wind_direction_10m,wind_gusts_10m");
    sb_printf(&url, "&hourly=temperature_2m,apparent_temperature,precipitation,weather_code,wind_speed_10m");
    sb_printf(&url, "&daily=weather_code,temperature_2m_max,temperature_2m_min,sunrise,sunset,"
                    "uv_index_max,precipitation_sum,wind_speed_10m_max,wind_direction_10m_dominant");
    sb_printf(&url, "&timezone=auto&forecast_days=5&forecast_hours=24");
    if (unit == 2)
        sb_printf(&url, "&temperature_unit=fahrenheit&wind_speed_unit=mph");
    char *urlstr = sb_take(&url);
    char *body = http_get(urlstr, NULL);
    free(urlstr);
    free(geo_body);
    if (!body)
        return NULL;

    jparser jp = { body, 0 };
    jval *root = jparse_value(&jp);
    jval *cur = jget(root, "current");
    jval *daily = jget(root, "daily");
    jval *hourly = jget(root, "hourly");
    int off = (int)jnum(jget(root, "utc_offset_seconds"), 0);
    int is_day = (int)jnum(jget(cur, "is_day"), 1);

    sbuf out = { 0 };
    if (hint && hint->city[0])
        ident = *hint;
    if (have && (!ident.city[0] || !ident.admin[0] || !ident.country[0] || !ident.cc[0])) {
        locent rev;
        if (reverse_geocode(lat, lon, &rev)) {
            if (!ident.city[0])
                snprintf(ident.city, sizeof ident.city, "%s", rev.city);
            if (!ident.admin[0])
                snprintf(ident.admin, sizeof ident.admin, "%s", rev.admin);
            if (!ident.country[0])
                snprintf(ident.country, sizeof ident.country, "%s", rev.country);
            if (!ident.cc[0])
                snprintf(ident.cc, sizeof ident.cc, "%s", rev.cc);
        }
    }
    if (!ident.city[0] && location)
        snprintf(ident.city, sizeof ident.city, "%s", location);

    sb_printf(&out, "{\"timestamp\":%ld,\"unit\":%d,\"units\":{},", (long)time(NULL), unit);
    sb_printf(&out, "\"locationInfo\":{\"locale\":\"" LOCALE_DEFAULT "\"");
    sb_printf(&out, ",\"city\":");
    sb_json_str(&out, ident.city);
    sb_printf(&out, ",\"admin\":");
    sb_json_str(&out, ident.admin);
    sb_printf(&out, ",\"country\":");
    sb_json_str(&out, ident.country);
    sb_printf(&out, ",\"countryCode\":");
    sb_json_str(&out, ident.cc);
    sb_printf(&out, ",\"locationId\":");
    sb_json_str(&out, location_id ? location_id : (location ? location : ""));
    sb_printf(&out, ",\"lat\":%.4f,\"lon\":%.4f,\"tzOffset\":%d,\"tzId\":\"GMT%+d:00\"},",
              lat, lon, off / 3600, off / 3600);

    int code = (int)jnum(jget(cur, "weather_code"), 0);
    sb_printf(&out, "\"currentConditions\":{\"temp\":%d,\"feelsLike\":%d,\"humid\":%d,\"text\":",
              (int)lround(jnum(jget(cur, "temperature_2m"), 0)),
              (int)lround(jnum(jget(cur, "apparent_temperature"), 0)),
              (int)lround(jnum(jget(cur, "relative_humidity_2m"), 0)));
    sb_json_str(&out, wmo_text(code));
    sb_printf(&out, ",\"icon\":%d,\"wGust\":%d,\"wSpeed\":%d,\"wDirText\":",
              wmo_icon(code, is_day),
              (int)lround(jnum(jget(cur, "wind_gusts_10m"), 0)),
              (int)lround(jnum(jget(cur, "wind_speed_10m"), 0)));
    sb_json_str(&out, compass(jnum(jget(cur, "wind_direction_10m"), 0)));
    long observed = iso_epoch(jstr(jget(cur, "time"), ""), off);
    if (!observed)
        observed = (long)time(NULL);
    sb_printf(&out, ",\"precip\":%.1f,\"uvText\":\"%.1f\",\"windchill\":%d,\"observationTime\":%ld},",
              jnum(jget(cur, "precipitation"), 0),
              jnum(jidx(jget(daily, "uv_index_max"), 0), 0),
              (int)lround(jnum(jget(cur, "apparent_temperature"), 0)),
              observed);

    sb_printf(&out, "\"daily\":[");
    for (int i = 0; i < 5; ++i) {
        const char *date = jstr(jidx(jget(daily, "time"), i), "");
        int dcode = (int)jnum(jidx(jget(daily, "weather_code"), i), 0);
        if (i)
            sb_printf(&out, ",");
        sb_printf(&out, "{\"validDate\":%ld,\"sunrise\":%ld,\"sunset\":%ld,",
                  date_epoch(date, off),
                  iso_epoch(jstr(jidx(jget(daily, "sunrise"), i), ""), off),
                  iso_epoch(jstr(jidx(jget(daily, "sunset"), i), ""), off));
        sb_printf(&out, "\"day\":{\"bluntPhrase\":");
        sb_json_str(&out, wmo_text(dcode));
        sb_printf(&out, ",\"phrase\":");
        sb_json_str(&out, wmo_text(dcode));
        sb_printf(&out, ",\"icon\":%d,\"wSpeed\":%d,\"wDirText\":",
                  wmo_icon(dcode, 1),
                  (int)lround(jnum(jidx(jget(daily, "wind_speed_10m_max"), i), 0)));
        sb_json_str(&out, compass(jnum(jidx(jget(daily, "wind_direction_10m_dominant"), i), 0)));
        sb_printf(&out, ",\"uv\":%d},", (int)lround(jnum(jidx(jget(daily, "uv_index_max"), i), 0)));
        sb_printf(&out, "\"night\":{\"bluntPhrase\":");
        sb_json_str(&out, wmo_text(dcode));
        sb_printf(&out, ",\"phrase\":");
        sb_json_str(&out, wmo_text(dcode));
        sb_printf(&out, ",\"icon\":%d,\"wSpeed\":%d,\"wDirText\":",
                  wmo_icon(dcode, 0),
                  (int)lround(jnum(jidx(jget(daily, "wind_speed_10m_max"), i), 0)));
        sb_json_str(&out, compass(jnum(jidx(jget(daily, "wind_direction_10m_dominant"), i), 0)));
        sb_printf(&out, ",\"uv\":0},\"maxTemp\":%d,\"minTemp\":%d}",
                  (int)lround(jnum(jidx(jget(daily, "temperature_2m_max"), i), 0)),
                  (int)lround(jnum(jidx(jget(daily, "temperature_2m_min"), i), 0)));
    }
    sb_printf(&out, "],");

    sb_printf(&out, "\"hourly\":[");
    int hn = hourly && jget(hourly, "time") ? jget(hourly, "time")->n : 0;
    if (hn > 24) hn = 24;
    for (int i = 0; i < hn; ++i) {
        const char *iso = jstr(jidx(jget(hourly, "time"), i), "");
        int hcode = (int)jnum(jidx(jget(hourly, "weather_code"), i), 0);
        int hour = 0;
        if (iso && strlen(iso) >= 16)
            sscanf(iso, "%*d-%*d-%*dT%d", &hour);
        if (i)
            sb_printf(&out, ",");
        sb_printf(&out, "{\"time\":%ld", iso_epoch(iso, off));
        sb_printf(&out, ",\"icon\":%d,\"temp\":%d,\"feelsLike\":%d,\"precip\":%.1f,\"text\":",
                  wmo_icon(hcode, hour >= 6 && hour < 20),
                  (int)lround(jnum(jidx(jget(hourly, "temperature_2m"), i), 0)),
                  (int)lround(jnum(jidx(jget(hourly, "apparent_temperature"), i), 0)),
                  jnum(jidx(jget(hourly, "precipitation"), i), 0));
        sb_json_str(&out, wmo_text(hcode));
        sb_printf(&out, "}");
    }
    sb_printf(&out, "],");

    char alert_url[128];
    int alert_count = append_alerts(&out, lat, lon, ident.cc, alert_url, sizeof alert_url);

    sb_printf(&out, "\"links\":{");
    sb_printf(&out, "\"current\":\"https://open-meteo.com/\",");
    sb_printf(&out, "\"maps\":\"https://www.windy.com/-Radar-radar?%.4f,%.4f,7,radar\",", lat, lon);
    sb_printf(&out, "\"tenday\":\"https://www.windy.com/-10-day-forecast-10day?%.4f,%.4f,8\"", lat, lon);
    if (alert_count > 0) {
        sb_printf(&out, ",\"alerts\":");
        sb_json_str(&out, alert_url);
    }
    sb_printf(&out, "}}");
    jfree(root);
    free(body);
    return sb_take(&out);
}

static char *build_weather_json(const char *location, int unit, const char *location_id)
{
    return build_weather_json_hint(location, unit, location_id, NULL);
}

/* -------------------------------------------------------- current position */

/* Network-provider replacement: the stock provider talks to a retired
 * BlackBerry server, so approximate the position from the public IP when the
 * OS location manager gives no fix. BigDataCloud's reverse-geocode-client
 * with no coordinates answers from the caller's IP and needs no key. */
static int ip_geolocate(double *lat, double *lon)
{
    char *body = http_get("https://api.bigdatacloud.net/data/reverse-geocode-client?localityLanguage=en", NULL);
    if (!body) {
        wlog("[wl] ip geolocation request failed\n");
        return 8;
    }
    jparser jp = { body, 0 };
    jval *root = jparse_value(&jp);
    *lat = jnum(jget(root, "latitude"), 0);
    *lon = jnum(jget(root, "longitude"), 0);
    int ok = *lat != 0 || *lon != 0;
    wlog("[wl] bdc ip location %.4f,%.4f (%s) ok=%d\n", *lat, *lon, jstr(jget(root, "city"), "?"), ok);
    jfree(root);
    free(body);
    return ok ? 0 : 8;
}

/* Ask the OS location manager for one position, waiting up to 30 s: the stock
 * library uses select() with a 10 s timeout and 3 attempts (sub_4d48).
 * Returns 0 with *lat/*lon set, or 8. */
static int get_current_position(double *lat, double *lon)
{
    lm_handle_t h = NULL;
    lm_error_t lerr = lm_open(&h);
    if (lerr != LM_ERR_NONE) {
        wlog("[wl] lm_open failed: %d\n", lerr);
        return 8;
    }

    bool enabled = false;
    location_manager_get_status(&enabled);
    wlog("[wl] location services enabled=%d\n", enabled ? 1 : 0);
    if (!enabled) {
        lm_close(&h);
        return 8;
    }

    lm_request_t req = NULL;
    lerr = lm_req_alloc(&req, LM_REQ_TYPE_LOCATION);
    if (lerr != LM_ERR_NONE) {
        wlog("[wl] lm_req_alloc failed: %d\n", lerr);
        lm_close(&h);
        return 8;
    }
    lm_loc_req_set_period(&req, 1.0);
    lm_loc_req_set_response_time(&req, 30);
    lm_loc_req_set_flag(&req, LM_LOC_REQ_FLAG_LAST_KNOWN_FIX_FIRST, true);
    lerr = lm_send_request(&h, &req);
    lm_req_free(&req);
    if (lerr != LM_ERR_NONE) {
        wlog("[wl] lm_send_request failed: %d\n", lerr);
        lm_close(&h);
        return 8;
    }

    lm_reply_t rep = NULL;
    if (lm_rep_alloc(&rep) != LM_ERR_NONE) {
        wlog("[wl] lm_rep_alloc failed\n");
        lm_close(&h);
        return 8;
    }

    int ok = 0;
    time_t deadline = time(NULL) + 30;
    while (!ok && time(NULL) < deadline) {
        size_t nfds = 0, n = 0;
        lerr = lm_get_num_fds(&h, &nfds);
        if (lerr != LM_ERR_NONE || nfds == 0) {
            wlog("[wl] lm_get_num_fds err=%d nfds=%d, retrying\n", lerr, (int)nfds);
            sleep(1);
            continue;
        }
        int fds[8];
        if (nfds > 8)
            nfds = 8;
        lerr = lm_get_fds(&h, fds, nfds, &n);
        if (lerr != LM_ERR_NONE) {
            wlog("[wl] lm_get_fds err=%d, retrying\n", lerr);
            sleep(1);
            continue;
        }

        fd_set set;
        FD_ZERO(&set);
        int maxfd = -1;
        for (size_t i = 0; i < n; ++i) {
            FD_SET(fds[i], &set);
            if (fds[i] > maxfd)
                maxfd = fds[i];
        }
        struct timeval tv = { 1, 0 };
        int sel = select(maxfd + 1, &set, NULL, NULL, &tv);
        if (sel <= 0)
            continue;

        lerr = lm_get_reply(&h, &set, &rep);
        if (lerr != LM_ERR_NONE) {
            wlog("[wl] lm_get_reply err=%d\n", lerr);
            continue;
        }
        lm_reply_type_t type;
        lm_rep_get_type(&rep, &type);
        if (type == LM_REP_TYPE_LOCATION) {
            lm_loc_rep_get_latitude(&rep, lat);
            lm_loc_rep_get_longitude(&rep, lon);
            wlog("[wl] location fix %.4f,%.4f\n", *lat, *lon);
            ok = 1;
        } else if (type == LM_REP_TYPE_ERROR) {
            lm_reply_error_code_t code = 0;
            const char *msg = "";
            lm_error_rep_get_code(&rep, &code);
            lm_error_rep_get_string(&rep, &msg);
            wlog("[wl] location error reply code=%d msg=%s\n", code, msg ? msg : "");
        }
        lm_rep_free(&rep);
        rep = NULL;
        if (!ok && lm_rep_alloc(&rep) != LM_ERR_NONE)
            break;
    }
    if (rep)
        lm_rep_free(&rep);
    lm_close(&h);
    if (!ok) {
        wlog("[wl] no location fix from LM, trying IP geolocation\n");
        return ip_geolocate(lat, lon);
    }
    return 0;
}

/* -------------------------------------------------------------- dispatching */

typedef struct req {
    struct req *next;
    pthread_t tid;
    volatile int cancelled;
    int kind;              /* 0 search, 1 weather by location, 2 current location */
    char *arg;
    int unit;
    cb_t cb;
    cb_noid_t cb_noid;
} req;

static req *g_list;
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;

static int deliver(req *r, char *json, int status, int error)
{
    uint32_t q0 = (uint32_t)__sync_add_and_fetch(&g_seq, 1);
    if (r->kind == 2) {
        if (r->cb_noid)
            r->cb_noid(q0, (uint32_t)status, (uint32_t)error, (uint32_t)json, 0);
    } else {
        if (r->cb)
            r->cb(r->arg, q0, (uint32_t)status, (uint32_t)error, (uint32_t)json, 0);
    }
    return 0;
}

static void *worker(void *p)
{
    req *r = p;
    if (r->cancelled)
        goto out;
    if (r->kind == 0) {
        char *json = build_search_json(r->arg);
        if (r->cancelled) { free(json); goto out; }
        deliver(r, json, json ? 0 : -1, json ? 0 : 1);
    } else if (r->kind == 1) {
        char *json = build_weather_json(r->arg, r->unit, r->arg);
        if (r->cancelled) { free(json); goto out; }
        deliver(r, json, json ? 0 : -1, json ? 0 : 1);
    } else {
        double lat, lon;
        if (get_current_position(&lat, &lon) != 0) {
            deliver(r, NULL, -1, 8);
        } else {
            char loc[64];
            snprintf(loc, sizeof loc, "%.4f,%.4f", lat, lon);
            char *json = build_weather_json(loc, r->unit, "LBS_LOCATION_ID");
            if (r->cancelled) {
                free(json);
                goto out;
            }
            deliver(r, json, json ? 0 : -1, json ? 0 : 1);
        }
    }
out:
    pthread_mutex_lock(&g_lock);
    req **pp = &g_list;
    while (*pp && *pp != r)
        pp = &(*pp)->next;
    if (*pp)
        *pp = r->next;
    pthread_mutex_unlock(&g_lock);
    free(r->arg);
    free(r);
    return NULL;
}

static int start_request(req *r, void *handle_out)
{
    pthread_mutex_lock(&g_lock);
    int rc = pthread_create(&r->tid, NULL, worker, r);
    if (!rc) {
        pthread_detach(r->tid);
        r->next = g_list;
        g_list = r;
        if (handle_out)
            *(pthread_t *)handle_out = r->tid;
    }
    pthread_mutex_unlock(&g_lock);
    return rc ? 10 : 0;
}

static req *new_req(int kind, const char *arg, int unit, cb_t cb, cb_noid_t cb_noid)
{
    req *r = calloc(1, sizeof *r);
    if (!r)
        return NULL;
    r->kind = kind;
    r->arg = arg ? strdup(arg) : NULL;
    r->unit = unit;
    r->cb = cb;
    r->cb_noid = cb_noid;
    return r;
}

/* ----------------------------------------------------------------- exports */

EXPORT int weather_init(void *log_fn)
{
    (void)log_fn;
    curl_global_init(CURL_GLOBAL_DEFAULT);
    g_ready = 1;
    wlog("[wl] weather_init\n");
    return 0;
}

EXPORT int weather_location_search(const char *query, void *out)
{
    if (!g_ready)
        return 12;
    char *json = build_search_json(query);
    if (out) {
        memset(out, 0, 0x38);
        ((uint32_t *)out)[1] = json ? 0 : 0xffffffff;
        ((uint32_t *)out)[2] = json ? 0 : 1;
        ((uint32_t *)out)[3] = (uint32_t)json;
    }
    return 0;
}

EXPORT int weather_location_search_async(const char *query, void *handle_out, cb_t cb)
{
    if (!g_ready)
        return 12;
    req *r = new_req(0, query, 1, cb, NULL);
    if (!r)
        return 10;
    return start_request(r, handle_out);
}

EXPORT int weather_current_location_forecast(void *unit, void *out)
{
    if (!g_ready)
        return 12;
    double lat, lon;
    int rc = get_current_position(&lat, &lon);
    char *json = NULL;
    if (!rc) {
        char loc[64];
        snprintf(loc, sizeof loc, "%.4f,%.4f", lat, lon);
        json = build_weather_json(loc, (int)(intptr_t)unit, "LBS_LOCATION_ID");
    }
    if (out) {
        memset(out, 0, 0x38);
        uint32_t *w = out;
        w[1] = json ? 0 : 0xffffffff;
        w[2] = json ? 0 : (rc ? rc : 1);
        w[3] = (uint32_t)json;
    }
    return json ? 0 : (rc ? rc : 1);
}

EXPORT int weather_current_location_forecast_async(int unit, void *handle_out, cb_noid_t cb)
{
    if (!g_ready)
        return 12;
    req *r = new_req(2, NULL, unit, NULL, cb);
    if (!r)
        return 10;
    return start_request(r, handle_out);
}

EXPORT int weather_location_forecast(const char *location, int unit, void *out)
{
    if (!g_ready)
        return 12;
    char *json = build_weather_json(location, unit, location);
    if (out) {
        memset(out, 0, 0x38);
        ((uint32_t *)out)[1] = json ? 0 : 0xffffffff;
        ((uint32_t *)out)[2] = json ? 0 : 1;
        ((uint32_t *)out)[3] = (uint32_t)json;
    }
    return 0;
}

EXPORT int weather_location_forecast_async(const char *location, int unit, void *handle_out, cb_t cb)
{
    if (!g_ready)
        return 12;
    req *r = new_req(1, location, unit, cb, NULL);
    if (!r)
        return 10;
    return start_request(r, handle_out);
}

EXPORT int weather_coord_location_forecast(float lat, float lon, int unit, void *out, cb_t cb)
{
    (void)cb;
    char loc[64];
    snprintf(loc, sizeof loc, "%.4f,%.4f", lat, lon);
    return weather_location_forecast(loc, unit, out);
}

EXPORT int weather_coord_location_forecast_async(float lat, float lon, int unit, void *handle_out, cb_t cb)
{
    char loc[64];
    snprintf(loc, sizeof loc, "%.4f,%.4f", lat, lon);
    return weather_location_forecast_async(loc, unit, handle_out, cb);
}

EXPORT int weather_current_location_conditions(void *a0, void *a1)
{
    return weather_current_location_forecast(a0, a1);
}

EXPORT int weather_current_location_conditions_async(int unit, void *handle_out, cb_noid_t cb)
{
    return weather_current_location_forecast_async(unit, handle_out, cb);
}

EXPORT int weather_location_conditions(const char *location, int unit, void *out)
{
    return weather_location_forecast(location, unit, out);
}

EXPORT int weather_location_conditions_async(const char *location, int unit, void *handle_out, cb_t cb)
{
    return weather_location_forecast_async(location, unit, handle_out, cb);
}

EXPORT int weather_coord_location_conditions(float lat, float lon, int unit, void *out, cb_t cb)
{
    return weather_coord_location_forecast(lat, lon, unit, out, cb);
}

EXPORT int weather_coord_location_conditions_async(float lat, float lon, int unit, void *handle_out, cb_t cb)
{
    return weather_coord_location_forecast_async(lat, lon, unit, handle_out, cb);
}

EXPORT int weather_cancel(void *handle)
{
    if (!g_ready)
        return 12;
    pthread_mutex_lock(&g_lock);
    int rc = 9;
    for (req *r = g_list; r; r = r->next) {
        if ((void *)r->tid == handle) {
            r->cancelled = 1;
            rc = 0;
            break;
        }
    }
    pthread_mutex_unlock(&g_lock);
    return rc;
}

EXPORT int weather_set_http_proxy_credentials(void *user, void *pass, void *extra)
{
    (void)extra;
    free(g_proxy_user);
    free(g_proxy_pass);
    g_proxy_user = user ? strdup(user) : NULL;
    g_proxy_pass = pass ? strdup(pass) : NULL;
    return 0;
}
