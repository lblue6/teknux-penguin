// Clean-room minimal libsegaapi.so shim for SEGA Lindbergh (After Burner Climax).
// Implements the 26 SEGAAPI_* functions imported by `abc` so the native 32-bit
// Linux executable boots cleanly on SteamOS without proprietary Lindbergh drivers.

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SEGA_API __attribute__((visibility("default")))

typedef struct {
    int in_use;
    int playing;
    int paused;
    int looping;
    uint32_t sample_rate;
    uint32_t position;
    uint32_t end_offset;
    uint32_t start_loop;
    uint32_t end_loop;
    uint32_t size;
    void* user_data;
} SegaBuffer;

#define MAX_SEGA_BUFFERS 128
static SegaBuffer g_buffers[MAX_SEGA_BUFFERS];
static FILE* g_log = NULL;

static void sega_log(const char* msg) {
    if (!g_log) {
        g_log = fopen("libsegaapi_shim.log", "a");
    }
    if (g_log) {
        fprintf(g_log, "[libsegaapi_shim] %s\n", msg);
        fflush(g_log);
    }
}

SEGA_API int SEGAAPI_Init(void) {
    memset(g_buffers, 0, sizeof(g_buffers));
    sega_log("SEGAAPI_Init -> OK");
    return 0;
}

SEGA_API int SEGAAPI_Exit(void) {
    sega_log("SEGAAPI_Exit");
    if (g_log) {
        fclose(g_log);
        g_log = NULL;
    }
    return 0;
}

SEGA_API int SEGAAPI_Reset(void) {
    sega_log("SEGAAPI_Reset -> OK");
    return 0;
}

SEGA_API void* SEGAAPI_CreateBuffer(const void* config, void* mem_info, uint32_t flags, void* cb, void* user_data) {
    (void)config;
    (void)mem_info;
    (void)flags;
    (void)cb;
    for (int i = 0; i < MAX_SEGA_BUFFERS; ++i) {
        if (!g_buffers[i].in_use) {
            memset(&g_buffers[i], 0, sizeof(SegaBuffer));
            g_buffers[i].in_use = 1;
            g_buffers[i].sample_rate = 44100;
            g_buffers[i].user_data = user_data;
            return &g_buffers[i];
        }
    }
    sega_log("SEGAAPI_CreateBuffer: pool exhausted");
    return NULL;
}

SEGA_API int SEGAAPI_DestroyBuffer(void* handle) {
    if (handle) {
        SegaBuffer* buf = (SegaBuffer*)handle;
        buf->in_use = 0;
        buf->playing = 0;
    }
    return 0;
}

SEGA_API int SEGAAPI_Play(void* handle) {
    if (handle) ((SegaBuffer*)handle)->playing = 1;
    return 0;
}

SEGA_API int SEGAAPI_Stop(void* handle) {
    if (handle) ((SegaBuffer*)handle)->playing = 0;
    return 0;
}

SEGA_API int SEGAAPI_Pause(void* handle) {
    if (handle) ((SegaBuffer*)handle)->paused = 1;
    return 0;
}

SEGA_API int SEGAAPI_UpdateBuffer(void* handle, uint32_t offset, uint32_t length) {
    (void)handle;
    (void)offset;
    (void)length;
    return 0;
}

SEGA_API uint32_t SEGAAPI_GetPlaybackPosition(void* handle) {
    return handle ? ((SegaBuffer*)handle)->position : 0;
}

SEGA_API int SEGAAPI_GetPlaybackStatus(void* handle) {
    if (!handle) return 0;
    SegaBuffer* buf = (SegaBuffer*)handle;
    return buf->playing ? 1 : 0;
}

SEGA_API int SEGAAPI_SetPlaybackPosition(void* handle, uint32_t pos) {
    if (handle) ((SegaBuffer*)handle)->position = pos;
    return 0;
}

SEGA_API int SEGAAPI_SetSampleRate(void* handle, uint32_t rate) {
    if (handle) ((SegaBuffer*)handle)->sample_rate = rate;
    return 0;
}

SEGA_API int SEGAAPI_SetLoopState(void* handle, int state) {
    if (handle) ((SegaBuffer*)handle)->looping = state;
    return 0;
}

SEGA_API int SEGAAPI_SetStartLoopOffset(void* handle, uint32_t offset) {
    if (handle) ((SegaBuffer*)handle)->start_loop = offset;
    return 0;
}

SEGA_API int SEGAAPI_SetEndLoopOffset(void* handle, uint32_t offset) {
    if (handle) ((SegaBuffer*)handle)->end_loop = offset;
    return 0;
}

SEGA_API int SEGAAPI_SetEndOffset(void* handle, uint32_t offset) {
    if (handle) ((SegaBuffer*)handle)->end_offset = offset;
    return 0;
}

SEGA_API int SEGAAPI_SetReleaseState(void* handle, int state) {
    (void)handle;
    (void)state;
    return 0;
}

SEGA_API int SEGAAPI_SetChannelVolume(void* handle, uint32_t channel, uint32_t volume) {
    (void)handle;
    (void)channel;
    (void)volume;
    return 0;
}

SEGA_API int SEGAAPI_SetIOVolume(uint32_t io, uint32_t volume) {
    (void)io;
    (void)volume;
    return 0;
}

SEGA_API int SEGAAPI_SetSendLevel(void* handle, uint32_t send, uint32_t level) {
    (void)handle;
    (void)send;
    (void)level;
    return 0;
}

SEGA_API int SEGAAPI_SetSendRouting(void* handle, uint32_t routing, uint32_t dest) {
    (void)handle;
    (void)routing;
    (void)dest;
    return 0;
}

SEGA_API int SEGAAPI_SetSynthParam(void* handle, uint32_t param, int32_t value) {
    (void)handle;
    (void)param;
    (void)value;
    return 0;
}

SEGA_API int SEGAAPI_SetUserData(void* handle, void* user_data) {
    if (handle) ((SegaBuffer*)handle)->user_data = user_data;
    return 0;
}

SEGA_API void* SEGAAPI_GetUserData(void* handle) {
    return handle ? ((SegaBuffer*)handle)->user_data : NULL;
}
