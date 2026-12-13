/* Host-side libretro smoke test. Provide only authorized BIOS/ROMs. */
#include <dlfcn.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../apps/retro/libretro.h"

static const char *directory, *mode;
static unsigned frame_number, video_frames, audio_frames;
static bool reported_input;

static void core_log(enum retro_log_level level, const char *format, ...) {
    if (level == RETRO_LOG_DEBUG || level == RETRO_LOG_WARN) return;
    va_list arguments;
    va_start(arguments, format);
    vfprintf(stderr, format, arguments);
    va_end(arguments);
}

static bool environment(unsigned command, void *data) {
    switch (command) {
        case RETRO_ENVIRONMENT_GET_LOG_INTERFACE:
            ((struct retro_log_callback *)data)->log = core_log;
            return true;
        case RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY:
        case RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY:
            *(const char **)data = directory;
            return true;
        case RETRO_ENVIRONMENT_GET_VARIABLE: {
            struct retro_variable *variable = data;
            variable->value = strcmp(variable->key, "fbalpha2012_neogeo_neogeo_mode") ? NULL : mode;
            return variable->value != NULL;
        }
        case RETRO_ENVIRONMENT_SET_PIXEL_FORMAT:
            return *(const enum retro_pixel_format *)data == RETRO_PIXEL_FORMAT_RGB565;
        case RETRO_ENVIRONMENT_GET_VARIABLE_UPDATE:
            *(bool *)data = false;
            return true;
        case RETRO_ENVIRONMENT_SET_VARIABLES:
        case RETRO_ENVIRONMENT_SET_INPUT_DESCRIPTORS:
        case RETRO_ENVIRONMENT_SET_CONTROLLER_INFO:
            return true;
        default: return false;
    }
}

static void video(const void *pixels, unsigned width, unsigned height, size_t pitch) {
    if (pixels && width && height && pitch >= width * 2) video_frames++;
}

static size_t audio(const int16_t *samples, size_t frames) {
    if (samples) audio_frames += frames;
    return frames;
}

static void poll(void) {}

static int16_t state(unsigned port, unsigned device, unsigned index, unsigned id) {
    if (port || device != RETRO_DEVICE_JOYPAD || index) return 0;
    const unsigned buttons[] = { RETRO_DEVICE_ID_JOYPAD_SELECT, RETRO_DEVICE_ID_JOYPAD_START,
        RETRO_DEVICE_ID_JOYPAD_B, RETRO_DEVICE_ID_JOYPAD_A, RETRO_DEVICE_ID_JOYPAD_Y, RETRO_DEVICE_ID_JOYPAD_X };
    if (frame_number >= 30 && frame_number < 210 && id == buttons[(frame_number - 30) / 30]) {
        reported_input = true;
        return frame_number % 30 == 0;
    }
    return 0;
}

#define SYMBOL(type, name) type name = (type)dlsym(library, #name); if (!name) { fprintf(stderr, "%s\n", dlerror()); return 1; }
#define CHECK(condition) if (!(condition)) { fprintf(stderr, "Check failed: %s\n", #condition); return 1; }

int main(int argc, char **argv) {
    if (argc != 4 && argc != 6) {
        fprintf(stderr, "Usage: %s core.so work-directory MVS|AES|UNIBIOS [first.zip second.zip]\n", argv[0]);
        return 2;
    }
    directory = argv[2];  // writable scratch directory for the core's saves
    mode = argv[3];
    void *library = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
    CHECK(library);
    typedef void (*no_args)(void);
    typedef void (*get_info)(struct retro_system_info *);
    typedef bool (*load_game)(const struct retro_game_info *);
    typedef void (*set_environment)(retro_environment_t);
    typedef void (*set_video)(retro_video_refresh_t);
    typedef void (*set_audio)(retro_audio_sample_batch_t);
    typedef void (*set_poll)(retro_input_poll_t);
    typedef void (*set_state)(retro_input_state_t);
    SYMBOL(no_args, retro_init);
    SYMBOL(no_args, retro_deinit);
    SYMBOL(no_args, retro_unload_game);
    SYMBOL(no_args, retro_run);
    SYMBOL(get_info, retro_get_system_info);
    SYMBOL(load_game, retro_load_game);
    SYMBOL(set_environment, retro_set_environment);
    SYMBOL(set_video, retro_set_video_refresh);
    SYMBOL(set_audio, retro_set_audio_sample_batch);
    SYMBOL(set_poll, retro_set_input_poll);
    SYMBOL(set_state, retro_set_input_state);

    struct retro_system_info info = {0};
    retro_get_system_info(&info);
    CHECK(info.need_fullpath && info.block_extract);
    CHECK(strstr(info.library_version, "0.2.97.29"));
    retro_set_environment(environment);
    retro_set_video_refresh(video);
    retro_set_audio_sample_batch(audio);
    retro_set_input_poll(poll);
    retro_set_input_state(state);

    for (unsigned attempt = 0; attempt < 4; attempt++) {
        char missing[1024];
        const char *set = attempt > 1 ? "pbobblen" : attempt ? "mslug" : "not-a-neogeo-driver";
        int length = snprintf(missing, sizeof missing, "%s/%s.zip", directory, set);
        CHECK(length >= 0 && (size_t)length < sizeof missing);
        const bool real = argc == 6 && (attempt == 1 || attempt == 3);
        struct retro_game_info game = { .path = real ? argv[4 + (attempt == 3)] : missing };
        retro_init();
        bool loaded = retro_load_game(&game);
        if (loaded != real) {
            fprintf(stderr, "Unexpected load result for %s (expected %s)\n", game.path, real ? "success" : "failure");
            retro_deinit();
            return 1;
        }
        if (loaded) {
            video_frames = audio_frames = 0;
            reported_input = false;
            for (frame_number = 0; frame_number < 240; frame_number++) retro_run();
            retro_unload_game();
            CHECK(video_frames && audio_frames && reported_input);
            printf("%s: %u video frames, %u stereo audio frames, joypad polled\n", game.path, video_frames, audio_frames);
        }
        retro_deinit();
    }
    dlclose(library);
    puts("Neo Geo libretro lifecycle checks passed.");
    return 0;
}
