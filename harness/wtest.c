/*
 * Oracle harness for the Weather app's libweatherlib.so.1.
 *
 * Runs on the BB10 device, calls the synchronous weather API against the
 * (patched-URL) original library and dumps the QueryResult words + the PPS
 * data string. Used to learn the exact output format before writing a
 * replacement library.
 *
 * Build: see build.sh (BB10 NDK qcc, armle-v7).
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

/* QueryResult as allocated by the sync wrappers: 0x38 bytes. */
typedef struct {
    uint32_t w[14];
} QR;

extern int weather_init(void *log_fn);
extern int weather_location_forecast(const char *location, int unit, QR *out);
extern int weather_location_search(const char *query, QR *out);

static int printable(const char *s)
{
    if (!s)
        return 0;
    for (int i = 0; i < 64 && s[i]; ++i) {
        unsigned char c = (unsigned char)s[i];
        if (c < 0x20 && c != '\n' && c != '\t')
            return 0;
        if (c >= 0x7f)
            return 0;
    }
    return 1;
}

static void dump(const char *tag, int rc, QR *qr)
{
    printf("== %s rc=%d\n", tag, rc);
    for (int i = 0; i < 14; ++i)
        printf("  [%02d] %08x %u\n", i, qr->w[i], qr->w[i]);
    /* the data field is a heap C string; try the plausible words */
    for (int i = 0; i < 14; ++i) {
        const char *s = (const char *)qr->w[i];
        if (qr->w[i] > 0x1000 && printable(s)) {
            printf("  word[%d] as string '%s'\n", i, s);
            break;
        }
    }
    fflush(stdout);
}

int main(int argc, char **argv)
{
    const char *mode = argc > 1 ? argv[1] : "all";
    printf("step: init (%s)\n", mode);
    fflush(stdout);
    weather_init(0);
    printf("step: init done\n");
    fflush(stdout);

    QR qr;
    if (!strcmp(mode, "all") || !strcmp(mode, "fc")) {
        printf("step: forecast\n");
        fflush(stdout);
        memset(&qr, 0, sizeof qr);
        int rc = weather_location_forecast("cityId:43.4643,-80.5204", 1, &qr);
        printf("step: forecast done\n");
        dump("location_forecast", rc, &qr);
    }
    if (!strcmp(mode, "all") || !strcmp(mode, "search")) {
        printf("step: search\n");
        fflush(stdout);
        memset(&qr, 0, sizeof qr);
        int rc = weather_location_search("Waterloo", &qr);
        dump("location_search", rc, &qr);
    }
    return 0;
}
