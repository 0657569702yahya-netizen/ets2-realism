#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <mmsystem.h>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <thread>
#include <algorithm>

#pragma comment(lib, "winmm.lib")

// ==========================================
// تعريفات SCS SDK 1.14 المدمجة (x64 ABI)
// ==========================================
typedef uint8_t  scs_u8_t;
typedef int32_t  scs_s32_t;
typedef uint32_t scs_u32_t;
typedef uint64_t scs_u64_t;
typedef float    scs_float_t;
typedef double   scs_double_t;
typedef const char* scs_string_t;
typedef void*    scs_context_t;
typedef scs_s32_t scs_result_t;
typedef scs_u32_t scs_value_type_t;
typedef scs_u32_t scs_log_type_t;
typedef scs_u32_t scs_event_t;
typedef scs_u32_t scs_input_device_type_t;

#define SCSAPI_RESULT extern "C" __declspec(dllexport) scs_result_t
#define SCSAPI_VOID   extern "C" __declspec(dllexport) void

constexpr scs_result_t SCS_RESULT_ok          = 0;
constexpr scs_result_t SCS_RESULT_unsupported = -1;
constexpr scs_result_t SCS_RESULT_not_found   = -4;
constexpr scs_u32_t    SCS_U32_NIL            = 0xFFFFFFFFu;
constexpr scs_u32_t    SCS_TELEMETRY_VERSION_1_01 = (1u << 16) | 1u;
constexpr scs_u32_t    SCS_INPUT_VERSION_1_00     = (1u << 16) | 0u;
constexpr scs_value_type_t SCS_VALUE_TYPE_float   = 5;
constexpr scs_u32_t    SCS_TELEMETRY_CHANNEL_FLAG_none = 0;
constexpr scs_input_device_type_t SCS_INPUT_DEVICE_TYPE_generic = 1;
constexpr scs_u32_t    SCS_INPUT_EVENT_CALLBACK_FLAG_first_after_activation = 1;

struct scs_value_bool_t  { scs_u8_t value; };
struct scs_value_float_t { scs_float_t value; };
struct scs_value_t {
    scs_value_type_t type;
    scs_u32_t _padding;
    union {
        scs_value_bool_t  value_bool;
        scs_value_float_t value_float;
        scs_double_t      _align[4];
    };
};

typedef void (*scs_log_t)(const scs_log_type_t type, const scs_string_t message);
struct scs_sdk_init_params_v100_t {
    scs_string_t game_id;
    scs_string_t game_name;
    scs_u32_t    game_version;
    scs_log_t    log;
};

typedef void (*scs_telemetry_event_callback_t)(const scs_event_t, const void* const, const scs_context_t);
typedef void (*scs_telemetry_channel_callback_t)(const scs_string_t, const scs_u32_t, const scs_value_t* const, const scs_context_t);

struct scs_telemetry_init_params_v101_t {
    scs_sdk_init_params_v100_t common;
    scs_result_t (*register_for_event)(const scs_event_t, const scs_telemetry_event_callback_t, const scs_context_t);
    scs_result_t (*unregister_from_event)(const scs_event_t);
    scs_result_t (*register_for_channel)(const scs_string_t, const scs_u32_t, const scs_value_type_t, const scs_u32_t, const scs_telemetry_channel_callback_t, const scs_context_t);
    scs_result_t (*unregister_from_channel)(const scs_string_t, const scs_u32_t, const scs_value_type_t);
};

struct scs_input_device_input_t {
    scs_string_t name;
    scs_string_t display_name;
    scs_value_type_t value_type;
};

struct scs_input_event_t {
    scs_u32_t input_index;
    union {
        scs_value_bool_t  value_bool;
        scs_value_float_t value_float;
    };
};

typedef void (*scs_input_active_callback_t)(const scs_u8_t active, const scs_context_t context);
typedef scs_result_t (*scs_input_event_callback_t)(scs_input_event_t* const event_info, const scs_u32_t flags, const scs_context_t context);

struct scs_input_device_t {
    scs_string_t name;
    scs_string_t display_name;
    scs_input_device_type_t type;
    scs_u32_t input_count;
    const scs_input_device_input_t* inputs;
    scs_input_active_callback_t input_active_callback;
    scs_input_event_callback_t  input_event_callback;
    scs_context_t callback_context;
};

struct scs_input_init_params_v100_t {
    scs_sdk_init_params_v100_t common;
    scs_result_t (*register_device)(const scs_input_device_t* const device_info);
};

// ==========================================
// الإعدادات والمنطق الأساسي للإضافة
// ==========================================
struct Config {
    bool enable_wind_audio = true;
    bool enable_speed_steering = true;

    int key_win_left_down  = 0xDB; // [
    int key_win_left_up    = 0xDD; // ]
    int key_win_right_down = 0xBA; // ;
    int key_win_right_up   = 0xDE; // '
    float win_travel_sec   = 3.5f;
    float wind_volume      = 0.45f;

    int key_steer_left     = 'A';
    int key_steer_right    = 'D';
    float base_steer_speed = 2.6f;
    float high_speed_damp  = 0.72f;
};

static Config g_cfg;
static std::atomic<bool>  g_running{false};
static std::atomic<float> g_speed_kmh{0.0f};
static std::atomic<float> g_win_left{0.0f};
static std::atomic<float> g_win_right{0.0f};
static std::atomic<float> g_steer_axis{0.0f};
static std::thread g_worker_thread;
static std::thread g_audio_thread;

static void LoadConfig() {
    char path[MAX_PATH] = {0};
    HMODULE hm = nullptr;
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                       GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       (LPCSTR)&LoadConfig, &hm);
    GetModuleFileNameA(hm, path, MAX_PATH);
    char* slash = strrchr(path, '\\');
    if (slash) strcpy_s(slash + 1, MAX_PATH - (slash - path + 1), "ets2_realism.ini");

    g_cfg.enable_wind_audio     = GetPrivateProfileIntA("General", "EnableWindAudio", 1, path) != 0;
    g_cfg.enable_speed_steering = GetPrivateProfileIntA("General", "EnableSpeedSteering", 1, path) != 0;
    g_cfg.key_win_left_down     = GetPrivateProfileIntA("Windows", "KeyLeftDown", 0xDB, path);
    g_cfg.key_win_left_up       = GetPrivateProfileIntA("Windows", "KeyLeftUp", 0xDD, path);
    g_cfg.key_win_right_down    = GetPrivateProfileIntA("Windows", "KeyRightDown", 0xBA, path);
    g_cfg.key_win_right_up      = GetPrivateProfileIntA("Windows", "KeyRightUp", 0xDE, path);
    g_cfg.wind_volume           = GetPrivateProfileIntA("Windows", "WindVolumePercent", 45, path) / 100.0f;
    g_cfg.high_speed_damp       = GetPrivateProfileIntA("Steering", "HighSpeedDampingPercent", 72, path) / 100.0f;
}

static void AudioThreadFunc() {
    WAVEFORMATEX wfx = {};
    wfx.wFormatTag      = WAVE_FORMAT_PCM;
    wfx.nChannels       = 2;
    wfx.nSamplesPerSec  = 44100;
    wfx.wBitsPerSample  = 16;
    wfx.nBlockAlign     = 4;
    wfx.nAvgBytesPerSec = 44100 * 4;

    HWAVEOUT hWaveOut = nullptr;
    if (waveOutOpen(&hWaveOut, WAVE_MAPPER, &wfx, 0, 0, CALLBACK_NULL) != MMSYSERR_NOERROR) {
        return;
    }

    constexpr int NUM_BUFS = 4;
    constexpr int SAMPLES  = 1024;
    int16_t buffers[NUM_BUFS][SAMPLES * 2];
    WAVEHDR headers[NUM_BUFS] = {};

    for (int i = 0; i < NUM_BUFS; ++i) {
        headers[i].lpData         = reinterpret_cast<LPSTR>(buffers[i]);
        headers[i].dwBufferLength = sizeof(buffers[i]);
        waveOutPrepareHeader(hWaveOut, &headers[i], sizeof(WAVEHDR));
    }

    uint32_t rng = 0x12345678;
    float lp_l = 0.0f, lp_r = 0.0f;
    float buffet_phase = 0.0f;

    while (g_running) {
        float speed = g_speed_kmh.load();
        float wl    = g_win_left.load();
        float wr    = g_win_right.load();

        float speed_norm = std::clamp((speed - 15.0f) / 165.0f, 0.0f, 1.0f);
        float max_win    = std::max(wl, wr);

        float imbalance  = std::fabs(wl - wr);
        float buffet_amt = (speed > 65.0f && imbalance > 0.25f)
                               ? std::clamp((speed - 65.0f) / 80.0f, 0.0f, 1.0f) * imbalance
                               : 0.0f;
        float buffet_freq = 14.0f + speed_norm * 10.0f;

        float cutoff_l = 0.015f + (wl * 0.22f * speed_norm);
        float cutoff_r = 0.015f + (wr * 0.22f * speed_norm);
        float vol_l    = g_cfg.wind_volume * speed_norm * (0.05f + 0.95f * wl);
        float vol_r    = g_cfg.wind_volume * speed_norm * (0.05f + 0.95f * wr);

        bool wrote = false;
        for (int b = 0; b < NUM_BUFS; ++b) {
            if (headers[b].dwFlags & WHDR_INQUEUE) continue;

            for (int s = 0; s < SAMPLES; ++s) {
                rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5;
                float noise = (static_cast<int32_t>(rng) / 2147483648.0f);

                lp_l += cutoff_l * (noise - lp_l);
                lp_r += cutoff_r * (noise - lp_r);

                buffet_phase += (2.0f * 3.14159265f * buffet_freq) / 44100.0f;
                if (buffet_phase > 6.2831853f) buffet_phase -= 6.2831853f;
                float pulse = 1.0f + buffet_amt * 0.55f * std::sinf(buffet_phase);

                float out_l = std::clamp(lp_l * vol_l * pulse * 2.4f, -1.0f, 1.0f);
                float out_r = std::clamp(lp_r * vol_r * pulse * 2.4f, -1.0f, 1.0f);

                if (speed < 15.0f || (max_win < 0.01f && speed < 60.0f)) {
                    out_l = out_r = 0.0f;
                }

                buffers[b][s * 2 + 0] = static_cast<int16_t>(out_l * 32767.0f);
                buffers[b][s * 2 + 1] = static_cast<int16_t>(out_r * 32767.0f);
            }

            waveOutWrite(hWaveOut, &headers[b], sizeof(WAVEHDR));
            wrote = true;
        }
        if (!wrote) Sleep(5);
    }

    waveOutReset(hWaveOut);
    for (int i = 0; i < NUM_BUFS; ++i) {
        waveOutUnprepareHeader(hWaveOut, &headers[i], sizeof(WAVEHDR));
    }
    waveOutClose(hWaveOut);
}

static void WorkerThreadFunc() {
    float cur_steer = 0.0f;
    constexpr float dt = 0.01f;

    while (g_running) {
        if (g_cfg.enable_wind_audio) {
            float step = dt / std::max(0.5f, g_cfg.win_travel_sec);
            float wl = g_win_left.load();
            float wr = g_win_right.load();

            if (GetAsyncKeyState(g_cfg.key_win_left_down) & 0x8000)  wl += step;
            if (GetAsyncKeyState(g_cfg.key_win_left_up) & 0x8000)    wl -= step;
            if (GetAsyncKeyState(g_cfg.key_win_right_down) & 0x8000) wr += step;
            if (GetAsyncKeyState(g_cfg.key_win_right_up) & 0x8000)   wr -= step;

            g_win_left.store(std::clamp(wl, 0.0f, 1.0f));
            g_win_right.store(std::clamp(wr, 0.0f, 1.0f));
        }

        if (g_cfg.enable_speed_steering) {
            float speed = g_speed_kmh.load();
            bool left   = (GetAsyncKeyState(g_cfg.key_steer_left) & 0x8000) != 0;
            bool right  = (GetAsyncKeyState(g_cfg.key_steer_right) & 0x8000) != 0;

            float speed_factor = std::clamp(speed / 160.0f, 0.0f, 1.0f);
            float weight_mult  = 1.0f - (speed_factor * g_cfg.high_speed_damp);
            float max_angle    = 1.0f - (speed_factor * 0.55f);

            float target = 0.0f;
            if (left && !right)  target = -max_angle;
            if (right && !left)  target =  max_angle;

            float rate = (target != 0.0f)
                             ? (g_cfg.base_steer_speed * weight_mult)
                             : (g_cfg.base_steer_speed * (1.2f + speed_factor));

            float diff = target - cur_steer;
            float max_delta = rate * dt;
            if (std::fabs(diff) <= max_delta) cur_steer = target;
            else cur_steer += (diff > 0.0f ? max_delta : -max_delta);

            g_steer_axis.store(std::clamp(cur_steer, -1.0f, 1.0f));
        }

        Sleep(10);
    }
}

static void telemetry_store_speed(const scs_string_t, const scs_u32_t,
                                  const scs_value_t* const value, const scs_context_t) {
    if (value && value->type == SCS_VALUE_TYPE_float) {
        g_speed_kmh.store(std::fabs(value->value_float.value) * 3.6f);
    }
}

SCSAPI_RESULT scs_telemetry_init(const scs_u32_t version, const void* const params) {
    if (version != SCS_TELEMETRY_VERSION_1_01) return SCS_RESULT_unsupported;

    const auto* vparams = static_cast<const scs_telemetry_init_params_v101_t*>(params);
    vparams->register_for_channel(
        "truck.speed",
        SCS_U32_NIL,
        SCS_VALUE_TYPE_float,
        SCS_TELEMETRY_CHANNEL_FLAG_none,
        telemetry_store_speed,
        nullptr
    );

    LoadConfig();
    g_running = true;
    g_worker_thread = std::thread(WorkerThreadFunc);
    if (g_cfg.enable_wind_audio) {
        g_audio_thread = std::thread(AudioThreadFunc);
    }
    return SCS_RESULT_ok;
}

SCSAPI_VOID scs_telemetry_shutdown(void) {
    g_running = false;
    if (g_worker_thread.joinable()) g_worker_thread.join();
    if (g_audio_thread.joinable())  g_audio_thread.join();
}

static scs_input_device_input_t g_input_def = {
    "speed_steer",
    "Speed-Sensitive Steering",
    SCS_VALUE_TYPE_float
};

static scs_result_t input_event_callback(scs_input_event_t* const event_info,
                                         const scs_u32_t flags, const scs_context_t) {
    if (flags & SCS_INPUT_EVENT_CALLBACK_FLAG_first_after_activation) {
        event_info->input_index = 0;
        event_info->value_float.value = g_steer_axis.load();
        return SCS_RESULT_ok;
    }
    static float last_sent = 0.0f;
    float cur = g_steer_axis.load();
    if (std::fabs(cur - last_sent) > 0.0005f) {
        last_sent = cur;
        event_info->input_index = 0;
        event_info->value_float.value = cur;
        return SCS_RESULT_ok;
    }
    return SCS_RESULT_not_found;
}

SCSAPI_RESULT scs_input_init(const scs_u32_t version, const void* const params) {
    if (version != SCS_INPUT_VERSION_1_00) return SCS_RESULT_unsupported;
    const auto* vparams = static_cast<const scs_input_init_params_v100_t*>(params);

    scs_input_device_t dev = {};
    dev.name                 = "ets2_realism_steer";
    dev.display_name         = "ETS2 Speed-Sensitive Steering";
    dev.type                 = SCS_INPUT_DEVICE_TYPE_generic;
    dev.input_count          = 1;
    dev.inputs               = &g_input_def;
    dev.input_active_callback = nullptr;
    dev.input_event_callback = input_event_callback;
    dev.callback_context     = nullptr;

    return vparams->register_device(&dev);
}

SCSAPI_VOID scs_input_shutdown(void) {}
