#include "wasapi_audio.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include <windows.h>
#include <audioclient.h>
#include <avrt.h>
#include <ksmedia.h>
#include <mmdeviceapi.h>
#include <objbase.h>
#include <propsys.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <iomanip>
#include <mutex>
#include <sstream>
#include <stdexcept>
#include <thread>

namespace genjam {
namespace {

constexpr PROPERTYKEY kPkeyDeviceFriendlyName = {
    {0xa45c254e, 0xdf1c, 0x4efd, {0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0}},
    14
};

constexpr GUID kSubformatIeeeFloat = {
    0x00000003, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}
};

#ifndef AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM
#define AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM 0x80000000
#endif
#ifndef AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY
#define AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY 0x08000000
#endif

template <typename T>
class ComPtr {
public:
    ComPtr() = default;
    ~ComPtr() { reset(); }

    ComPtr(const ComPtr &) = delete;
    ComPtr & operator=(const ComPtr &) = delete;

    ComPtr(ComPtr && other) noexcept : ptr_(other.ptr_) { other.ptr_ = nullptr; }
    ComPtr & operator=(ComPtr && other) noexcept {
        if (this != &other) {
            reset();
            ptr_ = other.ptr_;
            other.ptr_ = nullptr;
        }
        return *this;
    }

    void reset(T * p = nullptr) noexcept {
        if (ptr_ != nullptr) {
            ptr_->Release();
        }
        ptr_ = p;
    }

    T * get() const noexcept { return ptr_; }
    T * operator->() const noexcept { return ptr_; }
    T ** put() noexcept {
        reset();
        return &ptr_;
    }
    explicit operator bool() const noexcept { return ptr_ != nullptr; }

private:
    T * ptr_ = nullptr;
};

class ScopedComInit {
public:
    explicit ScopedComInit(DWORD coinit = COINIT_MULTITHREADED) {
        hr_ = CoInitializeEx(nullptr, coinit);
        should_uninit_ = (hr_ == S_OK || hr_ == S_FALSE);
        if (FAILED(hr_) && hr_ != RPC_E_CHANGED_MODE) {
            throw std::runtime_error("CoInitializeEx failed: " + hresult_to_string(hr_));
        }
    }
    ~ScopedComInit() {
        if (should_uninit_) {
            CoUninitialize();
        }
    }

    ScopedComInit(const ScopedComInit &) = delete;
    ScopedComInit & operator=(const ScopedComInit &) = delete;

    static std::string hresult_to_string(HRESULT hr) {
        std::ostringstream oss;
        oss << "0x" << std::hex << std::uppercase << std::setw(8) << std::setfill('0')
            << static_cast<uint32_t>(hr);
        return oss.str();
    }

private:
    HRESULT hr_ = S_OK;
    bool should_uninit_ = false;
};

std::string wide_to_utf8(const wchar_t * wstr) {
    if (wstr == nullptr || wstr[0] == L'\0') {
        return {};
    }
    const int needed = WideCharToMultiByte(CP_UTF8, 0, wstr, -1, nullptr, 0, nullptr, nullptr);
    if (needed <= 1) {
        return {};
    }
    std::string out(static_cast<size_t>(needed - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wstr, -1, out.data(), needed, nullptr, nullptr);
    return out;
}

std::wstring utf8_to_wide(const std::string & str) {
    if (str.empty()) {
        return {};
    }
    const int needed = MultiByteToWideChar(CP_UTF8, 0, str.c_str(), -1, nullptr, 0);
    if (needed <= 1) {
        return {};
    }
    std::wstring out(static_cast<size_t>(needed - 1), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, str.c_str(), -1, out.data(), needed);
    return out;
}

std::string get_device_id(IMMDevice * dev) {
    LPWSTR wid = nullptr;
    if (FAILED(dev->GetId(&wid)) || wid == nullptr) {
        return {};
    }
    std::string id = wide_to_utf8(wid);
    CoTaskMemFree(wid);
    return id;
}

std::string get_device_friendly_name(IMMDevice * dev) {
    ComPtr<IPropertyStore> store;
    if (FAILED(dev->OpenPropertyStore(STGM_READ, store.put())) || !store) {
        return {};
    }
    PROPVARIANT pv;
    PropVariantInit(&pv);
    std::string name;
    if (SUCCEEDED(store->GetValue(kPkeyDeviceFriendlyName, &pv))) {
        if (pv.vt == VT_LPWSTR && pv.pwszVal != nullptr) {
            name = wide_to_utf8(pv.pwszVal);
        }
    }
    PropVariantClear(&pv);
    return name;
}

void query_device_mix_format(IMMDevice * dev, int & out_rate, int & out_channels) {
    out_rate = 0;
    out_channels = 0;
    ComPtr<IAudioClient> client;
    if (FAILED(dev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr,
                             reinterpret_cast<void **>(client.put()))) || !client) {
        return;
    }
    WAVEFORMATEX * wfx = nullptr;
    if (SUCCEEDED(client->GetMixFormat(&wfx)) && wfx != nullptr) {
        out_rate = static_cast<int>(wfx->nSamplesPerSec);
        out_channels = static_cast<int>(wfx->nChannels);
        CoTaskMemFree(wfx);
    }
}

std::vector<AudioDeviceInfo> enumerate_flow(IMMDeviceEnumerator * enumerator, EDataFlow flow) {
    std::vector<AudioDeviceInfo> result;

    std::string default_id;
    ComPtr<IMMDevice> default_dev;
    if (SUCCEEDED(enumerator->GetDefaultAudioEndpoint(flow, eConsole, default_dev.put())) && default_dev) {
        default_id = get_device_id(default_dev.get());
    }

    ComPtr<IMMDeviceCollection> collection;
    if (FAILED(enumerator->EnumAudioEndpoints(flow, DEVICE_STATE_ACTIVE, collection.put())) || !collection) {
        return result;
    }

    UINT count = 0;
    if (FAILED(collection->GetCount(&count))) {
        return result;
    }

    result.reserve(count);
    for (UINT i = 0; i < count; ++i) {
        ComPtr<IMMDevice> dev;
        if (FAILED(collection->Item(i, dev.put())) || !dev) {
            continue;
        }
        AudioDeviceInfo info;
        info.id = get_device_id(dev.get());
        info.name = get_device_friendly_name(dev.get());
        if (info.name.empty()) {
            info.name = info.id;
        }
        info.is_capture = (flow == eCapture);
        info.is_default = (!default_id.empty() && info.id == default_id);
        query_device_mix_format(dev.get(), info.native_sample_rate, info.native_channels);
        info.is_mustang_lt = is_mustang_device_name(info.name);
        result.push_back(std::move(info));
    }

    return result;
}

WAVEFORMATEXTENSIBLE make_stereo_float32_format(int sample_rate, int channels) {
    WAVEFORMATEXTENSIBLE wfx{};
    wfx.Format.wFormatTag = WAVE_FORMAT_EXTENSIBLE;
    wfx.Format.nChannels = static_cast<WORD>(channels);
    wfx.Format.nSamplesPerSec = static_cast<DWORD>(sample_rate);
    wfx.Format.wBitsPerSample = 32;
    wfx.Format.nBlockAlign = static_cast<WORD>(channels * sizeof(float));
    wfx.Format.nAvgBytesPerSec = wfx.Format.nSamplesPerSec * wfx.Format.nBlockAlign;
    wfx.Format.cbSize = sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX);
    wfx.Samples.wValidBitsPerSample = 32;
    wfx.dwChannelMask = (channels == 2) ? (SPEAKER_FRONT_LEFT | SPEAKER_FRONT_RIGHT) : SPEAKER_FRONT_CENTER;
    wfx.SubFormat = kSubformatIeeeFloat;
    return wfx;
}

ComPtr<IMMDevice> open_endpoint(IMMDeviceEnumerator * enumerator,
                                EDataFlow flow,
                                const std::string & device_id) {
    ComPtr<IMMDevice> dev;
    HRESULT hr = S_OK;
    if (device_id.empty()) {
        hr = enumerator->GetDefaultAudioEndpoint(flow, eConsole, dev.put());
    } else {
        const std::wstring wid = utf8_to_wide(device_id);
        hr = enumerator->GetDevice(wid.c_str(), dev.put());
    }
    if (FAILED(hr) || !dev) {
        throw std::runtime_error(
            std::string("Failed to open WASAPI ") + (flow == eCapture ? "capture" : "render") +
            " endpoint: " + ScopedComInit::hresult_to_string(hr));
    }
    return dev;
}

HRESULT init_shared_client_48k(IAudioClient * client, int sample_rate, int channels, REFERENCE_TIME duration) {
    const DWORD flags = AUDCLNT_STREAMFLAGS_EVENTCALLBACK |
                        AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM |
                        AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY;

    WAVEFORMATEXTENSIBLE wfx_ext = make_stereo_float32_format(sample_rate, channels);
    HRESULT hr = client->Initialize(AUDCLNT_SHAREMODE_SHARED, flags, duration, 0,
                                    reinterpret_cast<const WAVEFORMATEX *>(&wfx_ext), nullptr);
    if (SUCCEEDED(hr)) {
        return hr;
    }

    WAVEFORMATEX wfx{};
    wfx.wFormatTag = WAVE_FORMAT_IEEE_FLOAT;
    wfx.nChannels = static_cast<WORD>(channels);
    wfx.nSamplesPerSec = static_cast<DWORD>(sample_rate);
    wfx.wBitsPerSample = 32;
    wfx.nBlockAlign = static_cast<WORD>(channels * sizeof(float));
    wfx.nAvgBytesPerSec = wfx.nSamplesPerSec * wfx.nBlockAlign;
    wfx.cbSize = 0;

    return client->Initialize(AUDCLNT_SHAREMODE_SHARED, flags, duration, 0, &wfx, nullptr);
}

bool is_all_ascii_digits(std::string_view s) {
    if (s.empty()) return false;
    for (unsigned char c : s) {
        if (!std::isdigit(c)) return false;
    }
    return true;
}

void atomic_max_store(std::atomic<float> & target, float value) noexcept {
    float cur = target.load(std::memory_order_relaxed);
    while (value > cur && !target.compare_exchange_weak(cur, value, std::memory_order_relaxed)) {
    }
}

}  // namespace

bool is_mustang_device_name(std::string_view name) {
    const std::string low = to_lower_ascii(name);
    return low.find("mustang") != std::string::npos ||
           low.find("fender") != std::string::npos;
}

int select_audio_device_index(const std::vector<AudioDeviceInfo> & devices,
                              const std::string & query,
                              bool auto_prefer_mustang) {
    if (devices.empty()) {
        return -1;
    }

    if (query.empty()) {
        if (auto_prefer_mustang) {
            int first_mustang = -1;
            for (size_t i = 0; i < devices.size(); ++i) {
                if (devices[i].is_mustang_lt) {
                    if (devices[i].is_default) {
                        return static_cast<int>(i);
                    }
                    if (first_mustang < 0) {
                        first_mustang = static_cast<int>(i);
                    }
                }
            }
            if (first_mustang >= 0) {
                return first_mustang;
            }
        }
        for (size_t i = 0; i < devices.size(); ++i) {
            if (devices[i].is_default) {
                return static_cast<int>(i);
            }
        }
        return 0;
    }

    if (is_all_ascii_digits(query)) {
        try {
            const size_t idx = std::stoull(query);
            if (idx < devices.size()) {
                return static_cast<int>(idx);
            }
        } catch (...) {
        }
    }

    const std::string qlow = to_lower_ascii(query);
    for (size_t i = 0; i < devices.size(); ++i) {
        if (to_lower_ascii(devices[i].name).find(qlow) != std::string::npos ||
            to_lower_ascii(devices[i].id).find(qlow) != std::string::npos) {
            return static_cast<int>(i);
        }
    }

    return -1;
}

AudioDeviceList list_audio_devices() {
    ScopedComInit com(COINIT_MULTITHREADED);

    ComPtr<IMMDeviceEnumerator> enumerator;
    const HRESULT hr = CoCreateInstance(
        __uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
        __uuidof(IMMDeviceEnumerator), reinterpret_cast<void **>(enumerator.put()));
    if (FAILED(hr) || !enumerator) {
        throw std::runtime_error(
            "CoCreateInstance(MMDeviceEnumerator) failed: " + ScopedComInit::hresult_to_string(hr));
    }

    AudioDeviceList list;
    list.capture = enumerate_flow(enumerator.get(), eCapture);
    list.render = enumerate_flow(enumerator.get(), eRender);
    return list;
}

struct WasapiAudioEngine::Impl {
    Impl(const WasapiConfig & cfg,
         SpscRingBuffer & cap_ring,
         SpscRingBuffer & ren_ring,
         SpscRingBuffer * mix_ring,
         SpscRingBuffer * v_in_ring,
         SpscRingBuffer * v_ren_ring)
        : config(cfg),
          capture_ring(cap_ring),
          render_ring(ren_ring),
          record_mix_ring(mix_ring),
          viz_input_ring(v_in_ring),
          viz_render_ring(v_ren_ring),
          dry_tap_ring(16384),
          prefill_frames(static_cast<size_t>(std::max(1, cfg.buffer_frames)) * kFrameSamples),
          input_gain(cfg.input_gain),
          wet_gain(cfg.wet_gain),
          dry_gain(cfg.dry_gain),
          input_channel_mode(static_cast<int>(cfg.input_channel)),
          magenta_active(cfg.magenta_active),
          viz_enabled(cfg.viz_enabled),
          viz_tap_source(static_cast<int>(cfg.viz_tap)),
          mix_record_enabled_(cfg.mix_record_enabled) {}

    ~Impl() {
        stop();
    }

    void record_error(const std::string & msg) {
        std::lock_guard<std::mutex> lock(error_mutex);
        if (last_error.empty()) {
            last_error = msg;
        }
    }

    void start() {
        if (running.load(std::memory_order_acquire)) {
            return;
        }

        stop_requested.store(false, std::memory_order_release);
        dry_tap_ring.clear();
        capture_overruns.store(0, std::memory_order_relaxed);
        render_underruns.store(0, std::memory_order_relaxed);
        captured_frames.store(0, std::memory_order_relaxed);
        rendered_frames.store(0, std::memory_order_relaxed);
        input_peak_dbfs.store(-120.0f, std::memory_order_relaxed);
        input_rms_dbfs.store(-120.0f, std::memory_order_relaxed);
        output_peak_dbfs.store(-120.0f, std::memory_order_relaxed);
        input_peak_latched.store(0.0f, std::memory_order_relaxed);
        output_peak_latched.store(0.0f, std::memory_order_relaxed);
        render_primed.store(false, std::memory_order_relaxed);
        render_active.store(false, std::memory_order_relaxed);
        reset_prime_flag.store(false, std::memory_order_relaxed);
        {
            std::lock_guard<std::mutex> lock(error_mutex);
            last_error.clear();
        }

        stop_event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        capture_event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        render_event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        capture_ready_event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        viz_ready_event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (!stop_event || !capture_event || !render_event || !capture_ready_event || !viz_ready_event) {
            cleanup_handles();
            throw std::runtime_error("CreateEventW failed for WASAPI audio engine");
        }

        owner_com = std::make_unique<ScopedComInit>(COINIT_MULTITHREADED);

        ComPtr<IMMDeviceEnumerator> enumerator;
        HRESULT hr = CoCreateInstance(
            __uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
            __uuidof(IMMDeviceEnumerator), reinterpret_cast<void **>(enumerator.put()));
        if (FAILED(hr) || !enumerator) {
            cleanup_all();
            throw std::runtime_error("MMDeviceEnumerator failed: " + ScopedComInit::hresult_to_string(hr));
        }

        // 1. Open capture endpoint (required)
        auto cap_dev = open_endpoint(enumerator.get(), eCapture, config.capture_device_id);
        hr = cap_dev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr,
                               reinterpret_cast<void **>(capture_client.put()));
        if (FAILED(hr) || !capture_client) {
            cleanup_all();
            throw std::runtime_error("Activate capture IAudioClient failed: " + ScopedComInit::hresult_to_string(hr));
        }

        REFERENCE_TIME cap_default_period = 100000;
        REFERENCE_TIME cap_min_period = 0;
        capture_client->GetDevicePeriod(&cap_default_period, &cap_min_period);
        hr = init_shared_client_48k(capture_client.get(), config.sample_rate, config.channels, cap_default_period);
        if (FAILED(hr)) {
            cleanup_all();
            throw std::runtime_error("Capture IAudioClient::Initialize(48kHz stereo f32) failed: " +
                                     ScopedComInit::hresult_to_string(hr));
        }
        hr = capture_client->SetEventHandle(capture_event);
        if (FAILED(hr)) {
            cleanup_all();
            throw std::runtime_error("Capture SetEventHandle failed: " + ScopedComInit::hresult_to_string(hr));
        }
        hr = capture_client->GetBufferSize(&cap_buf_frames);
        if (FAILED(hr)) {
            cleanup_all();
            throw std::runtime_error("Capture GetBufferSize failed: " + ScopedComInit::hresult_to_string(hr));
        }
        hr = capture_client->GetService(__uuidof(IAudioCaptureClient),
                                        reinterpret_cast<void **>(audio_capture.put()));
        if (FAILED(hr) || !audio_capture) {
            cleanup_all();
            throw std::runtime_error("Capture GetService(IAudioCaptureClient) failed: " +
                                     ScopedComInit::hresult_to_string(hr));
        }

        // 2. Open render endpoint (gracefully optional only if VisualizerOnly with no render device)
        bool has_render = false;
        try {
            auto ren_dev = open_endpoint(enumerator.get(), eRender, config.render_device_id);
            hr = ren_dev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr,
                                   reinterpret_cast<void **>(render_client.put()));
            if (FAILED(hr) || !render_client) {
                throw std::runtime_error("Activate render IAudioClient failed: " + ScopedComInit::hresult_to_string(hr));
            }

            REFERENCE_TIME ren_default_period = 100000;
            REFERENCE_TIME ren_min_period = 0;
            render_client->GetDevicePeriod(&ren_default_period, &ren_min_period);
            hr = init_shared_client_48k(render_client.get(), config.sample_rate, config.channels, ren_default_period);
            if (FAILED(hr)) {
                throw std::runtime_error("Render IAudioClient::Initialize(48kHz stereo f32) failed: " +
                                         ScopedComInit::hresult_to_string(hr));
            }
            hr = render_client->SetEventHandle(render_event);
            if (FAILED(hr)) {
                throw std::runtime_error("Render SetEventHandle failed: " + ScopedComInit::hresult_to_string(hr));
            }
            hr = render_client->GetBufferSize(&ren_buf_frames);
            if (FAILED(hr)) {
                throw std::runtime_error("Render GetBufferSize failed: " + ScopedComInit::hresult_to_string(hr));
            }
            hr = render_client->GetService(__uuidof(IAudioRenderClient),
                                           reinterpret_cast<void **>(audio_render.put()));
            if (FAILED(hr) || !audio_render) {
                throw std::runtime_error("Render GetService(IAudioRenderClient) failed: " +
                                         ScopedComInit::hresult_to_string(hr));
            }
            has_render = true;
        } catch (const std::exception &) {
            audio_render.reset();
            render_client.reset();
            ren_buf_frames = 0;
            if (magenta_active.load(std::memory_order_acquire)) {
                cleanup_all();
                throw;
            }
        }

        // Pre-allocate ALL scratch buffers before entering real-time audio callbacks (zero RT allocations).
        const size_t cap_scratch_frames = std::max<size_t>(cap_buf_frames, 4096);
        const size_t ren_scratch_frames = std::max<size_t>(ren_buf_frames, 4096);
        capture_scratch.assign(cap_scratch_frames * 2, 0.0f);
        render_wet_scratch.assign(ren_scratch_frames * 2, 0.0f);
        render_dry_scratch.assign(ren_scratch_frames * 2, 0.0f);
        render_mix_scratch.assign(ren_scratch_frames * 2, 0.0f);

        if (has_render) {
            BYTE * init_buf = nullptr;
            if (SUCCEEDED(audio_render->GetBuffer(ren_buf_frames, &init_buf)) && init_buf != nullptr) {
                std::memset(init_buf, 0, static_cast<size_t>(ren_buf_frames) * 2 * sizeof(float));
                audio_render->ReleaseBuffer(ren_buf_frames, AUDCLNT_BUFFERFLAGS_SILENT);
            }
        }

        hr = capture_client->Start();
        if (FAILED(hr)) {
            cleanup_all();
            throw std::runtime_error("Capture Start() failed: " + ScopedComInit::hresult_to_string(hr));
        }

        if (has_render) {
            hr = render_client->Start();
            if (FAILED(hr)) {
                capture_client->Stop();
                cleanup_all();
                throw std::runtime_error("Render Start() failed: " + ScopedComInit::hresult_to_string(hr));
            }
            render_active.store(true, std::memory_order_release);
        }

        running.store(true, std::memory_order_release);
        capture_thread = std::thread(&Impl::capture_loop, this);
        if (has_render) {
            render_thread = std::thread(&Impl::render_loop, this);
        }
    }

    void stop() {
        stop_requested.store(true, std::memory_order_release);
        if (stop_event != nullptr) SetEvent(stop_event);
        if (capture_ready_event != nullptr) SetEvent(capture_ready_event);
        if (viz_ready_event != nullptr) SetEvent(viz_ready_event);

        if (capture_thread.joinable()) {
            capture_thread.join();
        }
        if (render_thread.joinable()) {
            render_thread.join();
        }

        if (capture_client) {
            capture_client->Stop();
        }
        if (render_client) {
            render_client->Stop();
        }
        render_active.store(false, std::memory_order_release);
        running.store(false, std::memory_order_release);
        cleanup_all();
    }

    void capture_loop() {
        HRESULT com_hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        const bool com_uninit = (com_hr == S_OK || com_hr == S_FALSE);

        DWORD mmcss_task_idx = 0;
        HANDLE mmcss_handle = AvSetMmThreadCharacteristicsW(L"Pro Audio", &mmcss_task_idx);

        HANDLE wait_handles[2] = {stop_event, capture_event};
        const size_t max_chunk_frames = capture_scratch.size() / 2;

        while (!stop_requested.load(std::memory_order_acquire)) {
            const DWORD wait_res = WaitForMultipleObjects(2, wait_handles, FALSE, 100);
            if (wait_res == WAIT_OBJECT_0) {
                break;
            }
            if (wait_res != WAIT_OBJECT_0 + 1 && wait_res != WAIT_TIMEOUT) {
                record_error("Capture WaitForMultipleObjects failed");
                break;
            }

            UINT32 packet_frames = 0;
            HRESULT hr = audio_capture->GetNextPacketSize(&packet_frames);
            if (FAILED(hr)) {
                record_error("Capture GetNextPacketSize failed: " + ScopedComInit::hresult_to_string(hr));
                break;
            }

            while (packet_frames > 0 && !stop_requested.load(std::memory_order_acquire)) {
                BYTE * data = nullptr;
                UINT32 num_frames = 0;
                DWORD flags = 0;
                hr = audio_capture->GetBuffer(&data, &num_frames, &flags, nullptr, nullptr);
                if (FAILED(hr)) {
                    record_error("Capture GetBuffer failed: " + ScopedComInit::hresult_to_string(hr));
                    stop_requested.store(true, std::memory_order_release);
                    break;
                }

                const float gain = input_gain.load(std::memory_order_relaxed);
                const auto mode = static_cast<InputChannelMode>(input_channel_mode.load(std::memory_order_relaxed));
                const bool mag_on = magenta_active.load(std::memory_order_relaxed);
                const bool viz_on = viz_enabled.load(std::memory_order_relaxed);
                const auto tap = static_cast<VizTapSource>(viz_tap_source.load(std::memory_order_relaxed));
                const bool mix_rec = mix_record_enabled_.load(std::memory_order_relaxed) &&
                                     (record_mix_ring != nullptr);
                const bool need_dry_tap = (dry_gain.load(std::memory_order_relaxed) > 0.0f) ||
                                          mix_rec ||
                                          (viz_on && tap == VizTapSource::Mix);
                const bool silent = (flags & AUDCLNT_BUFFERFLAGS_SILENT) != 0 || data == nullptr;
                const float * src = reinterpret_cast<const float *>(data);

                float peak = 0.0f;
                double sum_sq = 0.0;

                size_t offset = 0;
                while (offset < num_frames) {
                    const size_t chunk = std::min<size_t>(max_chunk_frames, num_frames - offset);
                    if (silent) {
                        std::memset(capture_scratch.data(), 0, chunk * 2 * sizeof(float));
                    } else {
                        for (size_t i = 0; i < chunk; ++i) {
                            const size_t idx = (offset + i) * 2;
                            float out_l = 0.0f;
                            float out_r = 0.0f;
                            route_input_frame(src[idx], src[idx + 1], mode, gain, out_l, out_r);
                            capture_scratch[2 * i] = out_l;
                            capture_scratch[2 * i + 1] = out_r;

                            const float al = std::abs(out_l);
                            const float ar = std::abs(out_r);
                            if (al > peak) peak = al;
                            if (ar > peak) peak = ar;
                            sum_sq += static_cast<double>(out_l) * out_l + static_cast<double>(out_r) * out_r;
                        }
                    }

                    if (mag_on) {
                        const size_t pushed = capture_ring.push(capture_scratch.data(), chunk);
                        if (pushed < chunk) {
                            capture_overruns.fetch_add(1, std::memory_order_relaxed);
                        }
                    }
                    if (need_dry_tap && render_active.load(std::memory_order_relaxed)) {
                        (void)dry_tap_ring.push(capture_scratch.data(), chunk);
                    }
                    if (viz_on && viz_input_ring != nullptr &&
                        (tap == VizTapSource::Input || !render_active.load(std::memory_order_relaxed))) {
                        (void)viz_input_ring->push(capture_scratch.data(), chunk);
                    }
                    offset += chunk;
                }

                audio_capture->ReleaseBuffer(num_frames);

                if (num_frames > 0) {
                    captured_frames.fetch_add(num_frames, std::memory_order_relaxed);
                    const float rms = static_cast<float>(std::sqrt(sum_sq / (2.0 * static_cast<double>(num_frames))));
                    input_peak_dbfs.store(linear_to_dbfs(peak), std::memory_order_relaxed);
                    input_rms_dbfs.store(linear_to_dbfs(rms), std::memory_order_relaxed);
                    atomic_max_store(input_peak_latched, peak);
                }

                if (mag_on && capture_ring.available_read() >= kFrameSamples) {
                    SetEvent(capture_ready_event);
                }
                if (viz_on && viz_input_ring != nullptr &&
                    (tap == VizTapSource::Input || !render_active.load(std::memory_order_relaxed)) &&
                    viz_input_ring->available_read() >= 512) {
                    SetEvent(viz_ready_event);
                }

                hr = audio_capture->GetNextPacketSize(&packet_frames);
                if (FAILED(hr)) {
                    record_error("Capture GetNextPacketSize(loop) failed: " + ScopedComInit::hresult_to_string(hr));
                    stop_requested.store(true, std::memory_order_release);
                    break;
                }
            }
        }

        if (mmcss_handle != nullptr) {
            AvRevertMmThreadCharacteristics(mmcss_handle);
        }
        if (com_uninit) {
            CoUninitialize();
        }
    }

    void render_loop() {
        HRESULT com_hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        const bool com_uninit = (com_hr == S_OK || com_hr == S_FALSE);

        DWORD mmcss_task_idx = 0;
        HANDLE mmcss_handle = AvSetMmThreadCharacteristicsW(L"Pro Audio", &mmcss_task_idx);

        HANDLE wait_handles[2] = {stop_event, render_event};

        bool primed = false;
        bool in_underrun_recovery = false;
        bool was_magenta_active = magenta_active.load(std::memory_order_relaxed);
        float last_wet_l = 0.0f;
        float last_wet_r = 0.0f;
        int fade_out_pos = 0;
        int fade_in_pos = 64;
        constexpr int kFadeOutSamples = 128;
        constexpr int kFadeInSamples = 64;
        const size_t recovery_threshold = std::max<size_t>(kFrameSamples, prefill_frames);
        const size_t max_drift_frames = prefill_frames + 4 * kFrameSamples;

        while (!stop_requested.load(std::memory_order_acquire)) {
            const DWORD wait_res = WaitForMultipleObjects(2, wait_handles, FALSE, 100);
            if (wait_res == WAIT_OBJECT_0) {
                break;
            }
            if (wait_res != WAIT_OBJECT_0 + 1 && wait_res != WAIT_TIMEOUT) {
                record_error("Render WaitForMultipleObjects failed");
                break;
            }

            const bool mag_on = magenta_active.load(std::memory_order_relaxed);
            if (!mag_on && was_magenta_active) {
                // Transitioned into VisualizerOnly: gracefully drain stale wet audio, no underrun count!
                render_ring.discard(render_ring.available_read());
                primed = false;
                in_underrun_recovery = false;
                fade_out_pos = 0;
                render_primed.store(false, std::memory_order_relaxed);
            } else if (mag_on && !was_magenta_active) {
                render_ring.discard(render_ring.available_read());
                primed = false;
                in_underrun_recovery = false;
                fade_in_pos = 0;
                render_primed.store(false, std::memory_order_relaxed);
            }
            was_magenta_active = mag_on;

            if (reset_prime_flag.exchange(false, std::memory_order_acq_rel)) {
                render_ring.discard(render_ring.available_read());
                primed = false;
                in_underrun_recovery = false;
                fade_out_pos = kFadeOutSamples;
                fade_in_pos = 0;
                last_wet_l = 0.0f;
                last_wet_r = 0.0f;
                render_primed.store(false, std::memory_order_relaxed);
            }

            UINT32 padding = 0;
            HRESULT hr = render_client->GetCurrentPadding(&padding);
            if (FAILED(hr)) {
                record_error("Render GetCurrentPadding failed: " + ScopedComInit::hresult_to_string(hr));
                break;
            }
            if (padding >= ren_buf_frames) {
                continue;
            }

            const UINT32 frames_to_write = ren_buf_frames - padding;
            if (frames_to_write == 0) {
                continue;
            }

            BYTE * out_bytes = nullptr;
            hr = audio_render->GetBuffer(frames_to_write, &out_bytes);
            if (FAILED(hr) || out_bytes == nullptr) {
                record_error("Render GetBuffer failed: " + ScopedComInit::hresult_to_string(hr));
                break;
            }

            const size_t n = std::min<size_t>(frames_to_write, render_wet_scratch.size() / 2);

            if (!mag_on) {
                // VisualizerOnly mode: smooth fade-out tail if transitioning, otherwise pure silence on wet bus.
                if (fade_out_pos < kFadeOutSamples && (std::abs(last_wet_l) > 1e-6f || std::abs(last_wet_r) > 1e-6f)) {
                    for (size_t i = 0; i < n; ++i) {
                        if (fade_out_pos < kFadeOutSamples) {
                            const float g = 1.0f - static_cast<float>(fade_out_pos + 1) / static_cast<float>(kFadeOutSamples);
                            render_wet_scratch[2 * i] = last_wet_l * g;
                            render_wet_scratch[2 * i + 1] = last_wet_r * g;
                            ++fade_out_pos;
                        } else {
                            render_wet_scratch[2 * i] = 0.0f;
                            render_wet_scratch[2 * i + 1] = 0.0f;
                        }
                    }
                    if (fade_out_pos >= kFadeOutSamples) {
                        last_wet_l = 0.0f;
                        last_wet_r = 0.0f;
                    }
                } else {
                    std::memset(render_wet_scratch.data(), 0, n * 2 * sizeof(float));
                }
            } else {
                const size_t avail_wet = render_ring.available_read();
                if (avail_wet > max_drift_frames) {
                    render_ring.discard(avail_wet - (prefill_frames + kFrameSamples));
                }

                if (!primed) {
                    if (render_ring.available_read() >= prefill_frames) {
                        primed = true;
                        in_underrun_recovery = false;
                        fade_in_pos = 0;
                        render_primed.store(true, std::memory_order_relaxed);
                    }
                }

                if (!primed) {
                    std::memset(render_wet_scratch.data(), 0, n * 2 * sizeof(float));
                } else if (in_underrun_recovery) {
                    if (render_ring.available_read() >= recovery_threshold) {
                        in_underrun_recovery = false;
                        fade_in_pos = 0;
                    }
                    if (in_underrun_recovery) {
                        for (size_t i = 0; i < n; ++i) {
                            if (fade_out_pos < kFadeOutSamples) {
                                const float g = 1.0f - static_cast<float>(fade_out_pos + 1) / static_cast<float>(kFadeOutSamples);
                                render_wet_scratch[2 * i] = last_wet_l * g;
                                render_wet_scratch[2 * i + 1] = last_wet_r * g;
                                ++fade_out_pos;
                            } else {
                                render_wet_scratch[2 * i] = 0.0f;
                                render_wet_scratch[2 * i + 1] = 0.0f;
                            }
                        }
                    }
                }

                if (primed && !in_underrun_recovery) {
                    const size_t got = render_ring.pop(render_wet_scratch.data(), n);
                    if (got > 0) {
                        for (size_t i = 0; i < got && fade_in_pos < kFadeInSamples; ++i, ++fade_in_pos) {
                            const float g = static_cast<float>(fade_in_pos + 1) / static_cast<float>(kFadeInSamples);
                            render_wet_scratch[2 * i] *= g;
                            render_wet_scratch[2 * i + 1] *= g;
                        }
                        last_wet_l = render_wet_scratch[2 * (got - 1)];
                        last_wet_r = render_wet_scratch[2 * (got - 1) + 1];
                    }
                    if (got < n) {
                        render_underruns.fetch_add(1, std::memory_order_relaxed);
                        in_underrun_recovery = true;
                        fade_out_pos = 0;
                        for (size_t i = got; i < n; ++i) {
                            if (fade_out_pos < kFadeOutSamples) {
                                const float g = 1.0f - static_cast<float>(fade_out_pos + 1) / static_cast<float>(kFadeOutSamples);
                                render_wet_scratch[2 * i] = last_wet_l * g;
                                render_wet_scratch[2 * i + 1] = last_wet_r * g;
                                ++fade_out_pos;
                            } else {
                                render_wet_scratch[2 * i] = 0.0f;
                                render_wet_scratch[2 * i + 1] = 0.0f;
                            }
                        }
                    }
                }
            }

            const float g_wet = wet_gain.load(std::memory_order_relaxed);
            const float g_dry = dry_gain.load(std::memory_order_relaxed);
            const bool viz_on = viz_enabled.load(std::memory_order_relaxed);
            const auto tap = static_cast<VizTapSource>(viz_tap_source.load(std::memory_order_relaxed));
            const bool mix_rec = mix_record_enabled_.load(std::memory_order_relaxed) &&
                                 (record_mix_ring != nullptr);
            const bool need_dry = (g_dry > 0.0f) || mix_rec || (viz_on && tap == VizTapSource::Mix);

            if (need_dry) {
                const size_t dry_avail = dry_tap_ring.available_read();
                if (dry_avail > n + 960) {
                    dry_tap_ring.discard(dry_avail - n);
                }
                const size_t got_dry = dry_tap_ring.pop(render_dry_scratch.data(), n);
                if (got_dry < n) {
                    std::memset(render_dry_scratch.data() + got_dry * 2, 0, (n - got_dry) * 2 * sizeof(float));
                }
            } else {
                const size_t dry_avail = dry_tap_ring.available_read();
                if (dry_avail > 0) {
                    dry_tap_ring.discard(dry_avail);
                }
            }

            float * dst = reinterpret_cast<float *>(out_bytes);
            float out_peak = 0.0f;

            if (g_dry > 0.0f) {
                for (size_t i = 0; i < n; ++i) {
                    const float l = soft_limit(render_wet_scratch[2 * i] * g_wet + render_dry_scratch[2 * i] * g_dry);
                    const float r = soft_limit(render_wet_scratch[2 * i + 1] * g_wet + render_dry_scratch[2 * i + 1] * g_dry);
                    dst[2 * i] = l;
                    dst[2 * i + 1] = r;
                    out_peak = std::max(out_peak, std::max(std::abs(l), std::abs(r)));
                }
            } else {
                for (size_t i = 0; i < n; ++i) {
                    const float l = soft_limit(render_wet_scratch[2 * i] * g_wet);
                    const float r = soft_limit(render_wet_scratch[2 * i + 1] * g_wet);
                    dst[2 * i] = l;
                    dst[2 * i + 1] = r;
                    out_peak = std::max(out_peak, std::max(std::abs(l), std::abs(r)));
                }
            }

            if (frames_to_write > n) {
                std::memset(dst + n * 2, 0, (frames_to_write - n) * 2 * sizeof(float));
            }

            audio_render->ReleaseBuffer(frames_to_write, 0);

            const bool need_mix_buf = mix_rec || (viz_on && tap == VizTapSource::Mix);
            if (need_mix_buf) {
                const float mix_dry_gain = (g_dry > 0.0f) ? g_dry : 1.0f;
                for (size_t i = 0; i < n; ++i) {
                    render_mix_scratch[2 * i] = soft_limit(
                        render_wet_scratch[2 * i] * g_wet + render_dry_scratch[2 * i] * mix_dry_gain);
                    render_mix_scratch[2 * i + 1] = soft_limit(
                        render_wet_scratch[2 * i + 1] * g_wet + render_dry_scratch[2 * i + 1] * mix_dry_gain);
                }
                if (mix_rec) {
                    (void)record_mix_ring->push(render_mix_scratch.data(), n);
                }
            }

            if (viz_on && viz_render_ring != nullptr &&
                (tap == VizTapSource::Band || tap == VizTapSource::Mix)) {
                if (tap == VizTapSource::Band) {
                    // Use unity/wet-scaled band audio for visualizer tap
                    for (size_t i = 0; i < n; ++i) {
                        const float g = (g_wet > 0.01f) ? g_wet : 1.0f;
                        render_mix_scratch[2 * i] = soft_limit(render_wet_scratch[2 * i] * g);
                        render_mix_scratch[2 * i + 1] = soft_limit(render_wet_scratch[2 * i + 1] * g);
                    }
                    (void)viz_render_ring->push(render_mix_scratch.data(), n);
                } else {
                    (void)viz_render_ring->push(render_mix_scratch.data(), n);
                }
                if (viz_render_ring->available_read() >= 512) {
                    SetEvent(viz_ready_event);
                }
            }

            rendered_frames.fetch_add(frames_to_write, std::memory_order_relaxed);
            output_peak_dbfs.store(linear_to_dbfs(out_peak), std::memory_order_relaxed);
            atomic_max_store(output_peak_latched, out_peak);
        }

        if (mmcss_handle != nullptr) {
            AvRevertMmThreadCharacteristics(mmcss_handle);
        }
        if (com_uninit) {
            CoUninitialize();
        }
    }

    void cleanup_handles() noexcept {
        if (stop_event) { CloseHandle(stop_event); stop_event = nullptr; }
        if (capture_event) { CloseHandle(capture_event); capture_event = nullptr; }
        if (render_event) { CloseHandle(render_event); render_event = nullptr; }
        if (capture_ready_event) { CloseHandle(capture_ready_event); capture_ready_event = nullptr; }
        if (viz_ready_event) { CloseHandle(viz_ready_event); viz_ready_event = nullptr; }
    }

    void cleanup_all() noexcept {
        audio_capture.reset();
        audio_render.reset();
        capture_client.reset();
        render_client.reset();
        cleanup_handles();
        owner_com.reset();
    }

    WasapiConfig config;
    SpscRingBuffer & capture_ring;
    SpscRingBuffer & render_ring;
    SpscRingBuffer * record_mix_ring = nullptr;
    SpscRingBuffer * viz_input_ring = nullptr;
    SpscRingBuffer * viz_render_ring = nullptr;
    SpscRingBuffer dry_tap_ring;
    size_t prefill_frames = 2 * kFrameSamples;

    std::unique_ptr<ScopedComInit> owner_com;
    ComPtr<IAudioClient> capture_client;
    ComPtr<IAudioClient> render_client;
    ComPtr<IAudioCaptureClient> audio_capture;
    ComPtr<IAudioRenderClient> audio_render;
    UINT32 cap_buf_frames = 0;
    UINT32 ren_buf_frames = 0;

    HANDLE stop_event = nullptr;
    HANDLE capture_event = nullptr;
    HANDLE render_event = nullptr;
    HANDLE capture_ready_event = nullptr;
    HANDLE viz_ready_event = nullptr;

    std::vector<float> capture_scratch;
    std::vector<float> render_wet_scratch;
    std::vector<float> render_dry_scratch;
    std::vector<float> render_mix_scratch;

    std::thread capture_thread;
    std::thread render_thread;

    std::atomic<bool> running{false};
    std::atomic<bool> stop_requested{false};
    std::atomic<bool> reset_prime_flag{false};

    std::atomic<float> input_gain{1.0f};
    std::atomic<float> wet_gain{1.4f};
    std::atomic<float> dry_gain{0.0f};
    std::atomic<int> input_channel_mode{0};
    std::atomic<bool> magenta_active{true};
    std::atomic<bool> viz_enabled{true};
    std::atomic<int> viz_tap_source{0};
    std::atomic<bool> mix_record_enabled_{false};

    std::atomic<uint64_t> capture_overruns{0};
    std::atomic<uint64_t> render_underruns{0};
    std::atomic<uint64_t> captured_frames{0};
    std::atomic<uint64_t> rendered_frames{0};
    std::atomic<float> input_peak_dbfs{-120.0f};
    std::atomic<float> input_rms_dbfs{-120.0f};
    std::atomic<float> output_peak_dbfs{-120.0f};
    std::atomic<float> input_peak_latched{0.0f};
    std::atomic<float> output_peak_latched{0.0f};
    std::atomic<bool> render_primed{false};
    std::atomic<bool> render_active{false};

    mutable std::mutex error_mutex;
    std::string last_error;
};

WasapiAudioEngine::WasapiAudioEngine(const WasapiConfig & config,
                                     SpscRingBuffer & capture_ring,
                                     SpscRingBuffer & render_ring,
                                     SpscRingBuffer * record_mix_ring,
                                     SpscRingBuffer * viz_input_ring,
                                     SpscRingBuffer * viz_render_ring)
    : impl_(std::make_unique<Impl>(config, capture_ring, render_ring, record_mix_ring, viz_input_ring, viz_render_ring)) {}

WasapiAudioEngine::~WasapiAudioEngine() = default;

void WasapiAudioEngine::start() { impl_->start(); }
void WasapiAudioEngine::stop() { impl_->stop(); }

bool WasapiAudioEngine::is_running() const noexcept {
    return impl_->running.load(std::memory_order_acquire);
}

std::string WasapiAudioEngine::last_error() const {
    std::lock_guard<std::mutex> lock(impl_->error_mutex);
    return impl_->last_error;
}

bool WasapiAudioEngine::wait_for_capture_frame(uint32_t timeout_ms) const noexcept {
    if (impl_->capture_ring.available_read() >= kFrameSamples) {
        return true;
    }
    if (!impl_->capture_ready_event || !impl_->stop_event) {
        return false;
    }
    HANDLE handles[2] = {impl_->stop_event, impl_->capture_ready_event};
    const DWORD res = WaitForMultipleObjects(2, handles, FALSE, timeout_ms);
    return res == WAIT_OBJECT_0 + 1 || impl_->capture_ring.available_read() >= kFrameSamples;
}

bool WasapiAudioEngine::wait_for_viz_audio(uint32_t timeout_ms) const noexcept {
    if (!impl_->viz_ready_event || !impl_->stop_event) {
        return false;
    }
    HANDLE handles[2] = {impl_->stop_event, impl_->viz_ready_event};
    const DWORD res = WaitForMultipleObjects(2, handles, FALSE, timeout_ms);
    return res == WAIT_OBJECT_0 + 1;
}

void WasapiAudioEngine::set_input_gain(float gain) noexcept {
    impl_->input_gain.store(std::clamp(gain, 0.0f, 16.0f), std::memory_order_relaxed);
}

void WasapiAudioEngine::set_wet_gain(float gain) noexcept {
    impl_->wet_gain.store(std::clamp(gain, 0.0f, 8.0f), std::memory_order_relaxed);
}

void WasapiAudioEngine::set_dry_gain(float gain) noexcept {
    impl_->dry_gain.store(std::clamp(gain, 0.0f, 8.0f), std::memory_order_relaxed);
}

void WasapiAudioEngine::set_input_channel_mode(InputChannelMode mode) noexcept {
    impl_->input_channel_mode.store(static_cast<int>(mode), std::memory_order_relaxed);
}

void WasapiAudioEngine::set_magenta_active(bool active) noexcept {
    impl_->magenta_active.store(active, std::memory_order_release);
}

void WasapiAudioEngine::set_viz_enabled(bool enabled) noexcept {
    impl_->viz_enabled.store(enabled, std::memory_order_release);
}

void WasapiAudioEngine::set_viz_tap_source(VizTapSource tap) noexcept {
    impl_->viz_tap_source.store(static_cast<int>(tap), std::memory_order_release);
}

void WasapiAudioEngine::set_mix_record_enabled(bool enabled) noexcept {
    impl_->mix_record_enabled_.store(enabled, std::memory_order_release);
}

void WasapiAudioEngine::reset_render_prime() noexcept {
    impl_->reset_prime_flag.store(true, std::memory_order_release);
}

float WasapiAudioEngine::input_gain() const noexcept {
    return impl_->input_gain.load(std::memory_order_relaxed);
}

float WasapiAudioEngine::wet_gain() const noexcept {
    return impl_->wet_gain.load(std::memory_order_relaxed);
}

float WasapiAudioEngine::dry_gain() const noexcept {
    return impl_->dry_gain.load(std::memory_order_relaxed);
}

InputChannelMode WasapiAudioEngine::input_channel_mode() const noexcept {
    return static_cast<InputChannelMode>(impl_->input_channel_mode.load(std::memory_order_relaxed));
}

bool WasapiAudioEngine::magenta_active() const noexcept {
    return impl_->magenta_active.load(std::memory_order_acquire);
}

bool WasapiAudioEngine::viz_enabled() const noexcept {
    return impl_->viz_enabled.load(std::memory_order_acquire);
}

VizTapSource WasapiAudioEngine::viz_tap_source() const noexcept {
    return static_cast<VizTapSource>(impl_->viz_tap_source.load(std::memory_order_acquire));
}

bool WasapiAudioEngine::mix_record_enabled() const noexcept {
    return impl_->mix_record_enabled_.load(std::memory_order_acquire);
}

AudioStats WasapiAudioEngine::stats() const noexcept {
    AudioStats s;
    s.capture_overruns = impl_->capture_overruns.load(std::memory_order_relaxed);
    s.render_underruns = impl_->render_underruns.load(std::memory_order_relaxed);
    s.captured_frames = impl_->captured_frames.load(std::memory_order_relaxed);
    s.rendered_frames = impl_->rendered_frames.load(std::memory_order_relaxed);
    s.input_peak_dbfs = impl_->input_peak_dbfs.load(std::memory_order_relaxed);
    s.input_rms_dbfs = impl_->input_rms_dbfs.load(std::memory_order_relaxed);
    s.output_peak_dbfs = impl_->output_peak_dbfs.load(std::memory_order_relaxed);
    s.capture_ring_frames = impl_->capture_ring.available_read();
    s.render_ring_frames = impl_->render_ring.available_read();
    s.render_primed = impl_->render_primed.load(std::memory_order_relaxed);
    s.render_active = impl_->render_active.load(std::memory_order_relaxed);
    s.capture_buffer_frames = static_cast<int>(impl_->cap_buf_frames);
    s.render_buffer_frames = static_cast<int>(impl_->ren_buf_frames);
    return s;
}

float WasapiAudioEngine::consume_input_peak_linear() noexcept {
    return impl_->input_peak_latched.exchange(0.0f, std::memory_order_relaxed);
}

float WasapiAudioEngine::consume_output_peak_linear() noexcept {
    return impl_->output_peak_latched.exchange(0.0f, std::memory_order_relaxed);
}

}  // namespace genjam
