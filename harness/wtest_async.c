/*
 * Async oracle harness for the original libweatherlib.so.1.
 *
 * The async wrappers fully initialize their request struct, unlike the sync
 * ones which rely on registers left by the caller. The callback receives:
 *   r0 = location/query string, r1..r3 + stack = QueryResult words 0..4
 * QueryResult[1]=status, [2]=error, [3]=PPS data string, [4]=HTTP status.
 *
 * Build: see build.sh. Run on device after pathtrust.
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

typedef struct {
    uint32_t w[5];
} QRWords;

typedef void (*weather_cb)(const char *id, uint32_t q0, uint32_t q1, uint32_t q2, uint32_t q3, uint32_t q4);

extern int weather_init(void *log_fn);
extern int weather_location_search_async(const char *query, void *handle_out, weather_cb cb);
extern int weather_location_forecast_async(const char *location, int unit, void *handle_out, weather_cb cb);

static void on_search(const char *query, uint32_t q0, uint32_t q1, uint32_t q2, uint32_t q3, uint32_t q4)
{
    printf("== search cb query=%s q0=%08x q1(status)=%08x q2(err)=%08x q3(data)=%08x q4(http)=%08x\n",
           query ? query : "(null)", q0, q1, q2, q3, q4);
    if (q3)
        printf("   data: %s\n", (const char *)q3);
    fflush(stdout);
}

static void on_forecast(const char *location, uint32_t q0, uint32_t q1, uint32_t q2, uint32_t q3, uint32_t q4)
{
    printf("== forecast cb location=%s q0=%08x q1(status)=%08x q2(err)=%08x q3(data)=%08x q4(http)=%08x\n",
           location ? location : "(null)", q0, q1, q2, q3, q4);
    if (q3)
        printf("   data: %s\n", (const char *)q3);
    fflush(stdout);
}

int main(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    printf("init\n");
    fflush(stdout);
    weather_init(0);

    void *h1 = 0;
    int rc = weather_location_search_async("Waterloo", &h1, on_search);
    printf("search_async rc=%d handle=%p\n", rc, h1);
    fflush(stdout);
    sleep(12);

    void *h2 = 0;
    rc = weather_location_forecast_async("cityId:43.4643,-80.5204", 1, &h2, on_forecast);
    printf("forecast_async rc=%d handle=%p\n", rc, h2);
    fflush(stdout);
    sleep(12);
    return 0;
}
