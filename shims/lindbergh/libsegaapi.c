// Clean-room libsegaapi.so software synthesizer & 48 kHz stereo mixer shim
// for SEGA Lindbergh (After Burner Climax) on Linux / SteamOS (Steam Deck).
//
// Implements the 26 SEGAAPI_* functions imported by `abc` with the exact x86
// 32-bit ABI used by CRIWARE (`criauVoice_*`, `criauMemSynth_*`) and `LBRNA`
// (streaming ADX BGM / voice renderer), mixing up to 512 simultaneous voices
// with 5.1-to-stereo cabinet bus downmixing, cent-accurate pitch shifting,
// 0.1-dB attenuation, smooth release envelopes, and low-latency output via
// dynamically loaded PipeWire/PulseAudio (`libpulse-simple.so.0`) or ALSA
// (`libasound.so.2`).

#define _GNU_SOURCE
#include <dlfcn.h>
#include <math.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define SEGA_API __attribute__((visibility("default")))

#define SEGA_OUTPUT_RATE       48000u
#define SEGA_MIX_CHUNK_FRAMES  256u
#define SEGA_MAX_BUFFERS       512
#define SEGA_MAX_SENDS         8
#define SEGA_MAX_SYNTH_PARAMS  32
#define SEGA_UNUSED_BUS        0xFFFF0001u
#define SEGA_HABUF_ALLOC_MEM   0x00000001u

// Exact 0x24-byte HAWOSEBUFFERCONFIG layout verified against
// criauVoice_CreateBuffer (0x081df02b) and lbrna_create_sound_buffer (0x081cf6e0).
typedef void (*SegaBufferCallback)(void* handle, uint32_t message);

typedef struct {
    uint32_t dwPriority;      // +0x00
    uint32_t dwSampleRate;    // +0x04 (Hz, e.g. 48000)
    uint32_t bySampleFormat;  // +0x08 (0x20 = 16-bit signed LE PCM)
    uint32_t byNumChans;      // +0x0C (1 = mono, 2 = stereo interleaved)
    uint32_t dwReserved;      // +0x10
    void*    pUserData;       // +0x14
    uint32_t dwSize;          // +0x18 (buffer size in bytes)
    uint32_t dwOffset;        // +0x1C
    void*    pvData;          // +0x20 (PCM data pointer; allocated when NULL or flags & 1)
} SegaBufferConfig;

typedef struct {
    uint32_t phys_ch;
    uint32_t dst_bus;
    float    level;
} SegaSendRoute;

typedef struct {
    int                in_use;
    int                owns_data;
    int                playing;
    int                paused;
    int                looping;
    int                releasing;
    uint32_t           sample_rate;
    uint32_t           channels;
    uint32_t           bytes_per_sample;
    uint32_t           frame_bytes;
    uint32_t           size_bytes;
    uint32_t           start_loop_bytes;
    uint32_t           end_loop_bytes;
    uint32_t           end_offset_bytes;
    double             frame_pos;
    float              synth_gain;
    float              pitch_mul;
    float              release_env;
    float              ch_vol[2];
    SegaSendRoute      sends[SEGA_MAX_SENDS];
    int32_t            synth_params[SEGA_MAX_SYNTH_PARAMS];
    uint8_t*           data;
    SegaBufferCallback callback;
    void*              user_data;
} SegaBuffer;

// Minimal PulseAudio Simple dynamically loaded ABI (`libpulse-simple.so.0`)
typedef struct {
    int      format;   // PA_SAMPLE_S16LE = 3
    uint32_t rate;
    uint8_t  channels;
} PaSampleSpec;

typedef struct {
    uint32_t maxlength;
    uint32_t tlength;
    uint32_t prebuf;
    uint32_t minreq;
    uint32_t fragsize;
} PaBufferAttr;

typedef void* (*PaSimpleNewFn)(
    const char* server,
    const char* name,
    int dir,
    const char* dev,
    const char* stream_name,
    const PaSampleSpec* ss,
    const void* map,
    const PaBufferAttr* attr,
    int* error);
typedef int  (*PaSimpleWriteFn)(void* s, const void* data, size_t bytes, int* error);
typedef void (*PaSimpleFreeFn)(void* s);

// Minimal ALSA dynamically loaded fallback ABI (`libasound.so.2`)
typedef int  (*SndPcmOpenFn)(void** pcm, const char* name, int stream, int mode);
typedef int  (*SndPcmSetParamsFn)(void* pcm, int format, int access, unsigned int channels,
                                  unsigned int rate, int soft_resample, unsigned int latency_us);
typedef long (*SndPcmWriteiFn)(void* pcm, const void* buffer, unsigned long size);
typedef int  (*SndPcmRecoverFn)(void* pcm, int err, int silent);
typedef int  (*SndPcmCloseFn)(void* pcm);

static SegaBuffer      g_buffers[SEGA_MAX_BUFFERS];
static pthread_mutex_t g_mutex        = PTHREAD_MUTEX_INITIALIZER;
static pthread_t       g_mixer_thread;
static volatile int    g_mixer_active = 0;
static volatile int    g_mixer_stop   = 0;
static FILE*           g_log          = NULL;
static int             g_create_logs  = 0;
static int             g_play_logs    = 0;

static void sega_logf(const char* fmt, ...) {
    if (!g_log) {
        g_log = fopen("libsegaapi_shim.log", "a");
    }
    if (!g_log) {
        return;
    }
    va_list ap;
    va_start(ap, fmt);
    fprintf(g_log, "[libsegaapi_shim] ");
    vfprintf(g_log, fmt, ap);
    fprintf(g_log, "\n");
    fflush(g_log);
    va_end(ap);
}

static int is_valid_buffer_locked(const SegaBuffer* buf) {
    if (!buf) {
        return 0;
    }
    uintptr_t addr  = (uintptr_t)buf;
    uintptr_t start = (uintptr_t)&g_buffers[0];
    uintptr_t end   = (uintptr_t)&g_buffers[SEGA_MAX_BUFFERS];
    if (addr < start || addr >= end) {
        return 0;
    }
    if (((addr - start) % sizeof(SegaBuffer)) != 0) {
        return 0;
    }
    return buf->in_use;
}

static inline float u32_level_to_gain(uint32_t level) {
    if (level == 0u) {
        return 0.0f;
    }
    if (level >= 0xFFFFFFFFu) {
        return 1.0f;
    }
    return (float)((double)level / 4294967295.0);
}

static inline float read_sample_norm(const SegaBuffer* buf, uint32_t frame_idx, uint32_t ch) {
    uint32_t byte_off = frame_idx * buf->frame_bytes + ch * buf->bytes_per_sample;
    if (byte_off + buf->bytes_per_sample > buf->size_bytes) {
        return 0.0f;
    }
    if (buf->bytes_per_sample == 2u) {
        int16_t s = 0;
        memcpy(&s, buf->data + byte_off, sizeof(int16_t));
        return (float)s * (1.0f / 32768.0f);
    }
    int8_t s8 = (int8_t)(buf->data[byte_off] ^ 0x80u);
    return (float)s8 * (1.0f / 128.0f);
}

static inline void accumulate_bus_to_stereo(uint32_t dst_bus, float sample, float* out_l, float* out_r) {
    switch (dst_bus) {
        case 0u: // Front Left
            *out_l += sample;
            break;
        case 1u: // Front Right
            *out_r += sample;
            break;
        case 2u: // Center
            *out_l += sample * 0.70710678f;
            *out_r += sample * 0.70710678f;
            break;
        case 3u: // LFE / Cabinet Seat Subwoofer
            *out_l += sample * 0.50f;
            *out_r += sample * 0.50f;
            break;
        case 4u: // Rear Left
            *out_l += sample * 0.70710678f;
            break;
        case 5u: // Rear Right
            *out_r += sample * 0.70710678f;
            break;
        default: // SEGA_UNUSED_BUS (0xFFFF0001) or unmapped
            break;
    }
}

static void mix_audio_chunk(int16_t* out_s16, uint32_t num_frames) {
    float mix_lr[SEGA_MIX_CHUNK_FRAMES * 2];
    memset(mix_lr, 0, num_frames * 2u * sizeof(float));

    pthread_mutex_lock(&g_mutex);

    for (int i = 0; i < SEGA_MAX_BUFFERS; ++i) {
        SegaBuffer* buf = &g_buffers[i];
        if (!buf->in_use || !buf->playing || buf->paused || !buf->data || buf->frame_bytes == 0u) {
            continue;
        }

        uint32_t total_frames = buf->size_bytes / buf->frame_bytes;
        if (total_frames == 0u) {
            buf->playing = 0;
            continue;
        }

        uint32_t end_frames = buf->end_offset_bytes / buf->frame_bytes;
        if (end_frames == 0u || end_frames > total_frames) {
            end_frames = total_frames;
        }

        uint32_t loop_start = buf->start_loop_bytes / buf->frame_bytes;
        uint32_t loop_end   = buf->end_loop_bytes / buf->frame_bytes;
        if (loop_end == 0u || loop_end > total_frames) {
            loop_end = end_frames;
        }
        if (loop_start >= loop_end) {
            loop_start = 0u;
        }

        double eff_rate = (double)buf->sample_rate * (double)buf->pitch_mul;
        if (eff_rate < 100.0) {
            eff_rate = 100.0;
        } else if (eff_rate > 192000.0) {
            eff_rate = 192000.0;
        }
        double step = eff_rate / (double)SEGA_OUTPUT_RATE;

        // Pre-compute stereo pan gains per physical channel from the 7 Lindbergh sends.
        float ch_gain_l[2] = {0.0f, 0.0f};
        float ch_gain_r[2] = {0.0f, 0.0f};
        int   any_routed   = 0;
        for (int s = 0; s < SEGA_MAX_SENDS; ++s) {
            uint32_t pch = buf->sends[s].phys_ch;
            uint32_t bus = buf->sends[s].dst_bus;
            float    lvl = buf->sends[s].level;
            if (pch < 2u && bus <= 5u) {
                any_routed = 1;
                if (lvl > 0.0f) {
                    accumulate_bus_to_stereo(bus, lvl, &ch_gain_l[pch], &ch_gain_r[pch]);
                }
            }
        }
        if (!any_routed) {
            if (buf->channels == 1u) {
                ch_gain_l[0] = 1.0f;
                ch_gain_r[0] = 1.0f;
            } else {
                ch_gain_l[0] = 1.0f;
                ch_gain_r[1] = 1.0f;
            }
        }

        ch_gain_l[0] *= buf->synth_gain * buf->ch_vol[0];
        ch_gain_r[0] *= buf->synth_gain * buf->ch_vol[0];
        ch_gain_l[1] *= buf->synth_gain * buf->ch_vol[1];
        ch_gain_r[1] *= buf->synth_gain * buf->ch_vol[1];

        const float release_step = 1.0f / 720.0f; // Click-free 15 ms release ramp at 48 kHz

        for (uint32_t f = 0; f < num_frames; ++f) {
            if (buf->looping) {
                if (buf->frame_pos >= (double)loop_end) {
                    double span = (double)(loop_end - loop_start);
                    if (span >= 1.0) {
                        buf->frame_pos = (double)loop_start +
                                         fmod(buf->frame_pos - (double)loop_start, span);
                    } else {
                        buf->frame_pos = (double)loop_start;
                    }
                }
            } else if (buf->frame_pos >= (double)end_frames) {
                buf->playing   = 0;
                buf->releasing = 0;
                break;
            }

            if (buf->releasing) {
                buf->release_env -= release_step;
                if (buf->release_env <= 0.0f) {
                    buf->release_env = 0.0f;
                    buf->playing     = 0;
                    buf->releasing   = 0;
                    break;
                }
            }

            uint32_t idx0 = (uint32_t)buf->frame_pos;
            if (idx0 >= total_frames) {
                idx0 = total_frames - 1u;
            }
            uint32_t idx1 = idx0 + 1u;
            if (buf->looping && idx1 >= loop_end) {
                idx1 = loop_start;
            } else if (idx1 >= end_frames) {
                idx1 = idx0;
            }
            float frac = (float)(buf->frame_pos - (double)idx0);
            float env  = buf->release_env;

            float s0_a = read_sample_norm(buf, idx0, 0u);
            float s0_b = read_sample_norm(buf, idx1, 0u);
            float ch0  = (s0_a + (s0_b - s0_a) * frac) * env;

            float out_l = ch0 * ch_gain_l[0];
            float out_r = ch0 * ch_gain_r[0];

            if (buf->channels >= 2u) {
                float s1_a = read_sample_norm(buf, idx0, 1u);
                float s1_b = read_sample_norm(buf, idx1, 1u);
                float ch1  = (s1_a + (s1_b - s1_a) * frac) * env;
                out_l += ch1 * ch_gain_l[1];
                out_r += ch1 * ch_gain_r[1];
            }

            mix_lr[f * 2u]      += out_l;
            mix_lr[f * 2u + 1u] += out_r;

            buf->frame_pos += step;
        }
    }

    pthread_mutex_unlock(&g_mutex);

    // Soft-knee saturation + conversion to 16-bit signed stereo PCM.
    for (uint32_t i = 0; i < num_frames * 2u; ++i) {
        float x = mix_lr[i];
        if (x > 1.25f) {
            x = 1.0f;
        } else if (x < -1.25f) {
            x = -1.0f;
        } else if (x > 0.85f) {
            float t = (x - 0.85f) / 0.40f;
            x = 0.85f + 0.15f * (t / (1.0f + t));
        } else if (x < -0.85f) {
            float t = (-x - 0.85f) / 0.40f;
            x = -(0.85f + 0.15f * (t / (1.0f + t)));
        }
        int32_t pcm = (int32_t)(x * 32767.0f);
        if (pcm > 32767)       pcm = 32767;
        else if (pcm < -32768) pcm = -32768;
        out_s16[i] = (int16_t)pcm;
    }
}

static void ensure_pulse_runtime_env(void) {
    const char* xdg = getenv("XDG_RUNTIME_DIR");
    if (!xdg || !xdg[0]) {
        char candidate[64];
        snprintf(candidate, sizeof(candidate), "/run/user/%u", (unsigned)getuid());
        if (access(candidate, R_OK | X_OK) == 0) {
            setenv("XDG_RUNTIME_DIR", candidate, 0);
        }
    }
}

static void* sega_mixer_thread_main(void* arg) {
    (void)arg;
    ensure_pulse_runtime_env();

    void*           pa_lib    = NULL;
    void*           pa_stream = NULL;
    PaSimpleNewFn   fn_pa_new   = NULL;
    PaSimpleWriteFn fn_pa_write = NULL;
    PaSimpleFreeFn  fn_pa_free  = NULL;

    pa_lib = dlopen("libpulse-simple.so.0", RTLD_LAZY);
    if (!pa_lib) {
        pa_lib = dlopen("/usr/lib32/libpulse-simple.so.0", RTLD_LAZY);
    }
    if (pa_lib) {
        fn_pa_new   = (PaSimpleNewFn)dlsym(pa_lib, "pa_simple_new");
        fn_pa_write = (PaSimpleWriteFn)dlsym(pa_lib, "pa_simple_write");
        fn_pa_free  = (PaSimpleFreeFn)dlsym(pa_lib, "pa_simple_free");
        if (fn_pa_new && fn_pa_write && fn_pa_free) {
            PaSampleSpec ss;
            ss.format   = 3; // PA_SAMPLE_S16LE
            ss.rate     = SEGA_OUTPUT_RATE;
            ss.channels = 2;

            PaBufferAttr attr;
            attr.maxlength = (uint32_t)-1;
            attr.tlength   = 4096u; // ~21 ms low-latency target buffer
            attr.prebuf    = (uint32_t)-1;
            attr.minreq    = (uint32_t)-1;
            attr.fragsize  = (uint32_t)-1;

            int pa_err = 0;
            pa_stream = fn_pa_new(
                NULL,
                "Teknux Penguin",
                1 /* PA_STREAM_PLAYBACK */,
                NULL,
                "After Burner Climax",
                &ss,
                NULL,
                &attr,
                &pa_err);
            if (pa_stream) {
                sega_logf("Audio backend connected: PipeWire/PulseAudio 48000 Hz S16LE stereo");
            } else {
                sega_logf("pa_simple_new failed (err=%d); trying ALSA fallback", pa_err);
            }
        }
    }

    void*             alsa_lib       = NULL;
    void*             alsa_pcm       = NULL;
    SndPcmWriteiFn    fn_alsa_writei = NULL;
    SndPcmRecoverFn   fn_alsa_recov  = NULL;
    SndPcmCloseFn     fn_alsa_close  = NULL;

    if (!pa_stream) {
        alsa_lib = dlopen("libasound.so.2", RTLD_LAZY);
        if (!alsa_lib) {
            alsa_lib = dlopen("/usr/lib32/libasound.so.2", RTLD_LAZY);
        }
        if (alsa_lib) {
            SndPcmOpenFn      fn_open   = (SndPcmOpenFn)dlsym(alsa_lib, "snd_pcm_open");
            SndPcmSetParamsFn fn_params = (SndPcmSetParamsFn)dlsym(alsa_lib, "snd_pcm_set_params");
            fn_alsa_writei = (SndPcmWriteiFn)dlsym(alsa_lib, "snd_pcm_writei");
            fn_alsa_recov  = (SndPcmRecoverFn)dlsym(alsa_lib, "snd_pcm_recover");
            fn_alsa_close  = (SndPcmCloseFn)dlsym(alsa_lib, "snd_pcm_close");

            if (fn_open && fn_params && fn_alsa_writei && fn_alsa_close) {
                int rc = fn_open(&alsa_pcm, "default", 0 /* PLAYBACK */, 0);
                if (rc == 0 && alsa_pcm) {
                    rc = fn_params(
                        alsa_pcm,
                        2 /* SND_PCM_FORMAT_S16_LE */,
                        3 /* SND_PCM_ACCESS_RW_INTERLEAVED */,
                        2u,
                        SEGA_OUTPUT_RATE,
                        1,
                        25000u);
                    if (rc == 0) {
                        sega_logf("Audio backend connected: ALSA default 48000 Hz S16LE stereo");
                    } else {
                        sega_logf("snd_pcm_set_params failed (rc=%d)", rc);
                        fn_alsa_close(alsa_pcm);
                        alsa_pcm = NULL;
                    }
                } else {
                    sega_logf("snd_pcm_open('default') failed (rc=%d)", rc);
                    alsa_pcm = NULL;
                }
            }
        }
    }

    if (!pa_stream && !alsa_pcm) {
        sega_logf("WARNING: No audio sink reachable; running 48 kHz silent timing clock");
    }

    int16_t pcm_chunk[SEGA_MIX_CHUNK_FRAMES * 2];
    while (!g_mixer_stop) {
        mix_audio_chunk(pcm_chunk, SEGA_MIX_CHUNK_FRAMES);

        if (pa_stream) {
            int pa_err = 0;
            if (fn_pa_write(pa_stream, pcm_chunk, sizeof(pcm_chunk), &pa_err) < 0) {
                sega_logf("pa_simple_write error=%d -> switching to timing clock", pa_err);
                fn_pa_free(pa_stream);
                pa_stream = NULL;
            }
        } else if (alsa_pcm) {
            long written = fn_alsa_writei(alsa_pcm, pcm_chunk, SEGA_MIX_CHUNK_FRAMES);
            if (written < 0 && fn_alsa_recov) {
                fn_alsa_recov(alsa_pcm, (int)written, 1);
            }
        } else {
            usleep((SEGA_MIX_CHUNK_FRAMES * 1000000u) / SEGA_OUTPUT_RATE);
        }
    }

    if (pa_stream && fn_pa_free) {
        fn_pa_free(pa_stream);
    }
    if (alsa_pcm && fn_alsa_close) {
        fn_alsa_close(alsa_pcm);
    }
    return NULL;
}

static void start_mixer_if_needed(void) {
    if (g_mixer_active) {
        return;
    }
    g_mixer_stop = 0;
    if (pthread_create(&g_mixer_thread, NULL, sega_mixer_thread_main, NULL) == 0) {
        g_mixer_active = 1;
    } else {
        sega_logf("ERROR: pthread_create for SEGAAPI mixer failed");
    }
}

static void free_all_buffers_locked(void) {
    for (int i = 0; i < SEGA_MAX_BUFFERS; ++i) {
        if (g_buffers[i].in_use && g_buffers[i].owns_data && g_buffers[i].data) {
            free(g_buffers[i].data);
        }
        memset(&g_buffers[i], 0, sizeof(SegaBuffer));
    }
}

SEGA_API int SEGAAPI_Init(void) {
    pthread_mutex_lock(&g_mutex);
    free_all_buffers_locked();
    pthread_mutex_unlock(&g_mutex);

    sega_logf("SEGAAPI_Init -> starting 48 kHz arcade audio mixer");
    start_mixer_if_needed();
    return 0;
}

SEGA_API int SEGAAPI_Exit(void) {
    sega_logf("SEGAAPI_Exit");
    if (g_mixer_active) {
        g_mixer_stop = 1;
        pthread_join(g_mixer_thread, NULL);
        g_mixer_active = 0;
    }
    pthread_mutex_lock(&g_mutex);
    free_all_buffers_locked();
    pthread_mutex_unlock(&g_mutex);

    if (g_log) {
        fclose(g_log);
        g_log = NULL;
    }
    return 0;
}

SEGA_API int SEGAAPI_Reset(void) {
    pthread_mutex_lock(&g_mutex);
    for (int i = 0; i < SEGA_MAX_BUFFERS; ++i) {
        g_buffers[i].playing   = 0;
        g_buffers[i].paused    = 0;
        g_buffers[i].releasing = 0;
        g_buffers[i].frame_pos = 0.0;
    }
    pthread_mutex_unlock(&g_mutex);
    sega_logf("SEGAAPI_Reset -> OK");
    return 0;
}

SEGA_API int SEGAAPI_CreateBuffer(
    SegaBufferConfig*  config,
    SegaBufferCallback callback,
    uint32_t           flags,
    void**             ph_handle)
{
    if (!config || !ph_handle) {
        return -1;
    }
    start_mixer_if_needed();

    pthread_mutex_lock(&g_mutex);
    SegaBuffer* slot = NULL;
    for (int i = 0; i < SEGA_MAX_BUFFERS; ++i) {
        if (!g_buffers[i].in_use) {
            slot = &g_buffers[i];
            break;
        }
    }
    if (!slot) {
        pthread_mutex_unlock(&g_mutex);
        sega_logf("ERROR: SEGAAPI_CreateBuffer voice pool (%d) exhausted", SEGA_MAX_BUFFERS);
        *ph_handle = NULL;
        return -1;
    }

    uint32_t alloc_bytes = (config->dwSize > 0u) ? config->dwSize : 64u;
    uint8_t* pcm_ptr     = (uint8_t*)config->pvData;
    int      owns_mem    = 0;

    if ((flags & SEGA_HABUF_ALLOC_MEM) != 0u || pcm_ptr == NULL) {
        pcm_ptr = (uint8_t*)calloc(1u, alloc_bytes);
        if (!pcm_ptr) {
            pthread_mutex_unlock(&g_mutex);
            *ph_handle = NULL;
            return -1;
        }
        config->pvData = pcm_ptr;
        owns_mem = 1;
    }

    memset(slot, 0, sizeof(SegaBuffer));
    slot->in_use           = 1;
    slot->owns_data        = owns_mem;
    slot->sample_rate      = (config->dwSampleRate > 0u) ? config->dwSampleRate : SEGA_OUTPUT_RATE;
    slot->channels         = (config->byNumChans >= 2u) ? 2u : 1u;
    slot->bytes_per_sample = (config->bySampleFormat == 8u || config->bySampleFormat == 0x10u) ? 1u : 2u;
    slot->frame_bytes      = slot->channels * slot->bytes_per_sample;
    slot->size_bytes       = config->dwSize;
    slot->start_loop_bytes = 0u;
    slot->end_loop_bytes   = config->dwSize;
    slot->end_offset_bytes = config->dwSize;
    slot->frame_pos        = 0.0;
    slot->synth_gain       = 1.0f;
    slot->pitch_mul        = 1.0f;
    slot->release_env      = 1.0f;
    slot->ch_vol[0]        = 1.0f;
    slot->ch_vol[1]        = 1.0f;
    slot->data             = pcm_ptr;
    slot->callback         = callback;
    slot->user_data        = config->pUserData;

    // Match Lindbergh default routing table (0x082e2900 & criauVoice_InitVoiceParam):
    // send 0 -> Front Left (0), send 1 -> Front Right (1), sends 2..7 -> unused.
    slot->sends[0].phys_ch = 0u;
    slot->sends[0].dst_bus = 0u;
    slot->sends[0].level   = 0.0f;
    slot->sends[1].phys_ch = (slot->channels >= 2u) ? 1u : 0u;
    slot->sends[1].dst_bus = 1u;
    slot->sends[1].level   = 0.0f;
    for (int s = 2; s < SEGA_MAX_SENDS; ++s) {
        slot->sends[s].phys_ch = 0u;
        slot->sends[s].dst_bus = SEGA_UNUSED_BUS;
        slot->sends[s].level   = 0.0f;
    }

    *ph_handle = (void*)slot;
    int do_log = (g_create_logs < 24);
    if (do_log) {
        ++g_create_logs;
    }
    pthread_mutex_unlock(&g_mutex);

    if (do_log) {
        sega_logf("CreateBuffer -> handle=%p rate=%u fmt=0x%x ch=%u size=%u flags=0x%x data=%p",
                  (void*)slot, slot->sample_rate, config->bySampleFormat,
                  slot->channels, slot->size_bytes, flags, (void*)pcm_ptr);
    }
    return 0;
}

SEGA_API int SEGAAPI_DestroyBuffer(void* handle) {
    uint8_t* to_free = NULL;
    pthread_mutex_lock(&g_mutex);
    SegaBuffer* buf = (SegaBuffer*)handle;
    if (is_valid_buffer_locked(buf)) {
        if (buf->owns_data && buf->data) {
            to_free = buf->data;
        }
        memset(buf, 0, sizeof(SegaBuffer));
    }
    pthread_mutex_unlock(&g_mutex);
    free(to_free);
    return 0;
}

SEGA_API int SEGAAPI_Play(void* handle) {
    int do_log = 0;
    uint32_t rate = 0, ch = 0, sz = 0;
    pthread_mutex_lock(&g_mutex);
    SegaBuffer* buf = (SegaBuffer*)handle;
    if (is_valid_buffer_locked(buf)) {
        uint32_t total_frames = (buf->frame_bytes > 0u) ? (buf->size_bytes / buf->frame_bytes) : 0u;
        uint32_t end_frames   = (buf->frame_bytes > 0u) ? (buf->end_offset_bytes / buf->frame_bytes) : 0u;
        if (end_frames == 0u || end_frames > total_frames) {
            end_frames = total_frames;
        }
        if (!buf->paused && !buf->playing && buf->frame_pos >= (double)end_frames) {
            buf->frame_pos = 0.0;
        }
        buf->paused      = 0;
        buf->releasing   = 0;
        buf->release_env = 1.0f;
        buf->playing     = 1;
        if (g_play_logs < 24) {
            ++g_play_logs;
            do_log = 1;
            rate = buf->sample_rate;
            ch   = buf->channels;
            sz   = buf->size_bytes;
        }
    }
    pthread_mutex_unlock(&g_mutex);

    if (do_log) {
        sega_logf("Play(handle=%p rate=%u ch=%u size=%u)", handle, rate, ch, sz);
    }
    return 0;
}

SEGA_API int SEGAAPI_Stop(void* handle) {
    pthread_mutex_lock(&g_mutex);
    SegaBuffer* buf = (SegaBuffer*)handle;
    if (is_valid_buffer_locked(buf)) {
        buf->playing     = 0;
        buf->paused      = 0;
        buf->releasing   = 0;
        buf->release_env = 1.0f;
        buf->frame_pos   = 0.0;
    }
    pthread_mutex_unlock(&g_mutex);
    return 0;
}

SEGA_API int SEGAAPI_Pause(void* handle) {
    pthread_mutex_lock(&g_mutex);
    SegaBuffer* buf = (SegaBuffer*)handle;
    if (is_valid_buffer_locked(buf) && buf->playing) {
        buf->paused = 1;
    }
    pthread_mutex_unlock(&g_mutex);
    return 0;
}

SEGA_API int SEGAAPI_UpdateBuffer(void* handle, uint32_t offset, uint32_t length) {
    (void)handle;
    (void)offset;
    (void)length;
    // Game writes directly into config->pvData; memory visibility is synchronized by g_mutex.
    return 0;
}

SEGA_API uint32_t SEGAAPI_GetPlaybackPosition(void* handle) {
    uint32_t byte_pos = 0u;
    pthread_mutex_lock(&g_mutex);
    SegaBuffer* buf = (SegaBuffer*)handle;
    if (is_valid_buffer_locked(buf) && buf->size_bytes > 0u && buf->frame_bytes > 0u) {
        uint32_t frame = (uint32_t)buf->frame_pos;
        byte_pos = (frame * buf->frame_bytes) % buf->size_bytes;
    }
    pthread_mutex_unlock(&g_mutex);
    return byte_pos;
}

SEGA_API int SEGAAPI_GetPlaybackStatus(void* handle) {
    int status = 0; // 0 = STOPPED, 1 = PLAYING, 2 = PAUSED
    pthread_mutex_lock(&g_mutex);
    SegaBuffer* buf = (SegaBuffer*)handle;
    if (is_valid_buffer_locked(buf) && buf->playing) {
        status = buf->paused ? 2 : 1;
    }
    pthread_mutex_unlock(&g_mutex);
    return status;
}

SEGA_API int SEGAAPI_SetPlaybackPosition(void* handle, uint32_t pos) {
    pthread_mutex_lock(&g_mutex);
    SegaBuffer* buf = (SegaBuffer*)handle;
    if (is_valid_buffer_locked(buf) && buf->frame_bytes > 0u) {
        if (pos > buf->size_bytes) {
            pos = buf->size_bytes;
        }
        buf->frame_pos = (double)(pos / buf->frame_bytes);
    }
    pthread_mutex_unlock(&g_mutex);
    return 0;
}

SEGA_API int SEGAAPI_SetSampleRate(void* handle, uint32_t rate) {
    pthread_mutex_lock(&g_mutex);
    SegaBuffer* buf = (SegaBuffer*)handle;
    if (is_valid_buffer_locked(buf) && rate > 0u) {
        buf->sample_rate = rate;
    }
    pthread_mutex_unlock(&g_mutex);
    return 0;
}

SEGA_API int SEGAAPI_SetLoopState(void* handle, int state) {
    pthread_mutex_lock(&g_mutex);
    SegaBuffer* buf = (SegaBuffer*)handle;
    if (is_valid_buffer_locked(buf)) {
        buf->looping = (state != 0) ? 1 : 0;
    }
    pthread_mutex_unlock(&g_mutex);
    return 0;
}

SEGA_API int SEGAAPI_SetStartLoopOffset(void* handle, uint32_t offset) {
    pthread_mutex_lock(&g_mutex);
    SegaBuffer* buf = (SegaBuffer*)handle;
    if (is_valid_buffer_locked(buf)) {
        buf->start_loop_bytes = (offset <= buf->size_bytes) ? offset : 0u;
    }
    pthread_mutex_unlock(&g_mutex);
    return 0;
}

SEGA_API int SEGAAPI_SetEndLoopOffset(void* handle, uint32_t offset) {
    pthread_mutex_lock(&g_mutex);
    SegaBuffer* buf = (SegaBuffer*)handle;
    if (is_valid_buffer_locked(buf)) {
        buf->end_loop_bytes = (offset <= buf->size_bytes && offset > 0u) ? offset : buf->size_bytes;
    }
    pthread_mutex_unlock(&g_mutex);
    return 0;
}

SEGA_API int SEGAAPI_SetEndOffset(void* handle, uint32_t offset) {
    pthread_mutex_lock(&g_mutex);
    SegaBuffer* buf = (SegaBuffer*)handle;
    if (is_valid_buffer_locked(buf)) {
        buf->end_offset_bytes = (offset <= buf->size_bytes && offset > 0u) ? offset : buf->size_bytes;
    }
    pthread_mutex_unlock(&g_mutex);
    return 0;
}

SEGA_API int SEGAAPI_SetReleaseState(void* handle, int state) {
    pthread_mutex_lock(&g_mutex);
    SegaBuffer* buf = (SegaBuffer*)handle;
    if (is_valid_buffer_locked(buf)) {
        if (state != 0) {
            buf->releasing = 1;
        } else {
            buf->releasing   = 0;
            buf->release_env = 1.0f;
        }
    }
    pthread_mutex_unlock(&g_mutex);
    return 0;
}

SEGA_API int SEGAAPI_SetChannelVolume(void* handle, uint32_t channel, uint32_t volume) {
    pthread_mutex_lock(&g_mutex);
    SegaBuffer* buf = (SegaBuffer*)handle;
    if (is_valid_buffer_locked(buf) && channel < 2u) {
        buf->ch_vol[channel] = u32_level_to_gain(volume);
    }
    pthread_mutex_unlock(&g_mutex);
    return 0;
}

SEGA_API int SEGAAPI_SetIOVolume(uint32_t io, uint32_t volume) {
    static int s_io_logs = 0;
    if (s_io_logs < 12) {
        ++s_io_logs;
        sega_logf("SetIOVolume(io=%u volume=0x%x)", io, volume);
    }
    return 0;
}

SEGA_API int SEGAAPI_SetSendRouting(void* handle, uint32_t phys_ch, uint32_t send_idx, uint32_t dst_bus) {
    pthread_mutex_lock(&g_mutex);
    SegaBuffer* buf = (SegaBuffer*)handle;
    if (is_valid_buffer_locked(buf) && send_idx < SEGA_MAX_SENDS) {
        buf->sends[send_idx].phys_ch = phys_ch;
        buf->sends[send_idx].dst_bus = dst_bus;
    }
    pthread_mutex_unlock(&g_mutex);
    return 0;
}

SEGA_API int SEGAAPI_SetSendLevel(void* handle, uint32_t phys_ch, uint32_t send_idx, uint32_t level) {
    pthread_mutex_lock(&g_mutex);
    SegaBuffer* buf = (SegaBuffer*)handle;
    if (is_valid_buffer_locked(buf) && send_idx < SEGA_MAX_SENDS) {
        buf->sends[send_idx].phys_ch = phys_ch;
        buf->sends[send_idx].level   = u32_level_to_gain(level);
    }
    pthread_mutex_unlock(&g_mutex);
    return 0;
}

SEGA_API int SEGAAPI_SetSynthParam(void* handle, uint32_t param, int32_t value) {
    pthread_mutex_lock(&g_mutex);
    SegaBuffer* buf = (SegaBuffer*)handle;
    if (is_valid_buffer_locked(buf)) {
        if (param < SEGA_MAX_SYNTH_PARAMS) {
            buf->synth_params[param] = value;
        }
        if (param == 0u) {
            // Attenuation in 0.1 dB units: 0 = 0 dB (1.0), 0x5A0 (1440) = -144 dB (silence).
            if (value <= 0) {
                buf->synth_gain = 1.0f;
            } else if (value >= 0x5A0) {
                buf->synth_gain = 0.0f;
            } else {
                buf->synth_gain = powf(10.0f, -(float)value / 200.0f);
            }
        } else if (param == 1u) {
            // Pitch shift in cents (1200 cents = 1 octave).
            int32_t cents = value;
            if (cents < -4800)      cents = -4800;
            else if (cents > 4800)  cents = 4800;
            buf->pitch_mul = powf(2.0f, (float)cents / 1200.0f);
        }
    }
    pthread_mutex_unlock(&g_mutex);
    return 0;
}

SEGA_API int SEGAAPI_SetUserData(void* handle, void* user_data) {
    pthread_mutex_lock(&g_mutex);
    SegaBuffer* buf = (SegaBuffer*)handle;
    if (is_valid_buffer_locked(buf)) {
        buf->user_data = user_data;
    }
    pthread_mutex_unlock(&g_mutex);
    return 0;
}

SEGA_API void* SEGAAPI_GetUserData(void* handle) {
    void* ud = NULL;
    pthread_mutex_lock(&g_mutex);
    SegaBuffer* buf = (SegaBuffer*)handle;
    if (is_valid_buffer_locked(buf)) {
        ud = buf->user_data;
    }
    pthread_mutex_unlock(&g_mutex);
    return ud;
}

SEGA_API int SEGAAPI_GetLastStatus(void) {
    return 0;
}
