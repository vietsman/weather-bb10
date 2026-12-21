/*
 * Minimal screen capture for BB10: reads the primary display and writes a PPM.
 * Usage: bbshot <output.ppm>
 * Build with the BB10 NDK qcc, link -lscreen.
 */
#include <screen/screen.h>
#include <stdio.h>
#include <stdlib.h>

int main(int argc, char **argv)
{
    const char *path = argc > 1 ? argv[1] : "/tmp/shot.ppm";
    screen_context_t ctx;

    if (screen_create_context(&ctx, SCREEN_DISPLAY_MANAGER_CONTEXT)) {
        perror("screen_create_context");
        return 1;
    }

    int ndisplays = 0;
    if (screen_get_context_property_iv(ctx, SCREEN_PROPERTY_DISPLAY_COUNT, &ndisplays) || ndisplays < 1) {
        perror("display count");
        return 1;
    }
    screen_display_t *displays = calloc((size_t)ndisplays, sizeof(*displays));
    if (!displays || screen_get_context_property_pv(ctx, SCREEN_PROPERTY_DISPLAYS, (void **)displays)) {
        perror("displays");
        return 1;
    }

    int size[2] = { 0, 0 };
    screen_get_display_property_iv(displays[0], SCREEN_PROPERTY_SIZE, size);
    fprintf(stderr, "primary display %dx%d\n", size[0], size[1]);

    screen_window_t win;
    if (screen_create_window(&win, ctx)) {
        perror("screen_create_window");
        return 1;
    }
    int usage = SCREEN_USAGE_READ;
    int format = SCREEN_FORMAT_RGBA8888;
    screen_set_window_property_iv(win, SCREEN_PROPERTY_USAGE, &usage);
    screen_set_window_property_iv(win, SCREEN_PROPERTY_FORMAT, &format);
    screen_set_window_property_iv(win, SCREEN_PROPERTY_BUFFER_SIZE, size);
    if (screen_create_window_buffers(win, 1)) {
        perror("screen_create_window_buffers");
        return 1;
    }

    screen_buffer_t buffer;
    screen_get_window_property_pv(win, SCREEN_PROPERTY_RENDER_BUFFERS, (void **)&buffer);
    if (screen_read_display(displays[0], buffer, 0, NULL, 0)) {
        perror("screen_read_display");
        return 1;
    }

    void *ptr = NULL;
    int stride = 0;
    screen_get_buffer_property_pv(buffer, SCREEN_PROPERTY_POINTER, &ptr);
    screen_get_buffer_property_iv(buffer, SCREEN_PROPERTY_STRIDE, &stride);
    if (!ptr) {
        fprintf(stderr, "no buffer pointer\n");
        return 1;
    }

    FILE *f = fopen(path, "wb");
    if (!f) {
        perror(path);
        return 1;
    }
    fprintf(f, "P6\n%d %d\n255\n", size[0], size[1]);
    for (int y = 0; y < size[1]; ++y) {
        unsigned char *row = (unsigned char *)ptr + (size_t)y * stride;
        for (int x = 0; x < size[0]; ++x) {
            fputc(row[x * 4 + 0], f);
            fputc(row[x * 4 + 1], f);
            fputc(row[x * 4 + 2], f);
        }
    }
    fclose(f);
    fprintf(stderr, "wrote %s\n", path);
    return 0;
}
