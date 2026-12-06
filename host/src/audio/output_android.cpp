// Android audio output: AAudio float stereo at the same fixed rate as the
// macOS CoreAudio path (output.mm), with the same WAV capture, silent and
// clockless modes. When AAudio cannot open a stream the mix keeps running on
// a 10 ms system-clock thread, exactly like the macOS fallback, so the game's
// audio clock never stalls.
#include "output.hpp"
#include "stream.hpp"

#include "../settings.hpp"

#include <aaudio/AAudio.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <thread>
#include <vector>

namespace ma::host::audio {

namespace {

constexpr uint32_t kRate = 48000;
constexpr uint32_t kFallbackFrames = kRate / 100;

struct Capture {
    std::mutex mutex;
    FILE* file = nullptr;
    uint64_t frames = 0;
    std::vector<int16_t> scratch;
};

struct Output {
    std::mutex mutex;
    bool started = false;
    std::atomic<RenderFn> render{nullptr};
    OutputOptions options;
    AAudioStream* stream = nullptr;
    std::thread fallback;
    std::atomic<bool> fallback_run{false};
    std::atomic<bool> reopen_pending{false};
    Capture capture;
};

Output& out() {
    static Output* o = new Output;
    return *o;
}

void write_u32(FILE* f, uint32_t v) { std::fwrite(&v, 4, 1, f); }
void write_u16(FILE* f, uint16_t v) { std::fwrite(&v, 2, 1, f); }

void write_wav_header(FILE* f, uint64_t frames) {
    uint32_t data = static_cast<uint32_t>(std::min<uint64_t>(frames * 4, 0xffffffffu - 36));
    std::fseek(f, 0, SEEK_SET);
    std::fwrite("RIFF", 1, 4, f);
    write_u32(f, 36 + data);
    std::fwrite("WAVEfmt ", 1, 8, f);
    write_u32(f, 16);
    write_u16(f, 1);
    write_u16(f, 2);
    write_u32(f, kRate);
    write_u32(f, kRate * 4);
    write_u16(f, 4);
    write_u16(f, 16);
    std::fwrite("data", 1, 4, f);
    write_u32(f, data);
}

void produce(float* buffer, uint32_t frames) {
    Output& o = out();
    std::memset(buffer, 0, sizeof(float) * 2 * frames);
    if (RenderFn render = o.render.load()) {
        render(buffer, frames, kRate);
    }
    mix_streams(buffer, frames, kRate);
    for (uint32_t i = 0; i < 2 * frames; ++i) {
        buffer[i] = std::clamp(buffer[i], -1.0f, 1.0f);
    }
    Capture& c = o.capture;
    std::lock_guard lock(c.mutex);
    if (!c.file) {
        return;
    }
    c.scratch.resize(static_cast<size_t>(frames) * 2);
    for (size_t i = 0; i < c.scratch.size(); ++i) {
        c.scratch[i] = static_cast<int16_t>(std::lrint(buffer[i] * 32767.0f));
    }
    std::fwrite(c.scratch.data(), sizeof(int16_t), c.scratch.size(), c.file);
    c.frames += frames;
}

aaudio_data_callback_result_t data_callback(AAudioStream*, void*, void* audio, int32_t frames) {
    produce(static_cast<float*>(audio), static_cast<uint32_t>(frames));
    return AAUDIO_CALLBACK_RESULT_CONTINUE;
}

void reopen_locked(Output& o);

void fallback_loop() {
    Output& o = out();
    std::vector<float> scratch(static_cast<size_t>(kFallbackFrames) * 2);
    auto next = std::chrono::steady_clock::now();
    while (o.fallback_run.load()) {
        produce(scratch.data(), kFallbackFrames);
        next += std::chrono::milliseconds(10);
        auto now = std::chrono::steady_clock::now();
        if (next < now - std::chrono::milliseconds(200)) {
            next = now;
        }
        std::this_thread::sleep_until(next);
    }
}

void stop_fallback(Output& o) {
    if (o.fallback.joinable()) {
        o.fallback_run = false;
        o.fallback.join();
    }
}

void start_fallback(Output& o) {
    if (o.fallback.joinable()) {
        return;
    }
    o.fallback_run = true;
    o.fallback = std::thread(fallback_loop);
}

void close_stream(Output& o) {
    if (o.stream) {
        AAudioStream_requestStop(o.stream);
        AAudioStream_close(o.stream);
        o.stream = nullptr;
    }
}

// AAudio reports device changes (headphones, Bluetooth) by disconnecting the
// stream; the callback runs on an AAudio thread that must not close it, so the
// reopen happens on a detached helper.
void error_callback(AAudioStream*, void*, aaudio_result_t error) {
    Output& o = out();
    std::fprintf(stderr, "[AUDIO] stream error %s; reopening\n", AAudio_convertResultToText(error));
    if (o.reopen_pending.exchange(true)) {
        return;
    }
    std::thread([] {
        Output& o = out();
        std::lock_guard lock(o.mutex);
        o.reopen_pending = false;
        reopen_locked(o);
    }).detach();
}

bool open_stream(Output& o) {
    AAudioStreamBuilder* builder = nullptr;
    aaudio_result_t rc = AAudio_createStreamBuilder(&builder);
    if (rc != AAUDIO_OK) {
        std::fprintf(stderr, "[AUDIO] AAudio_createStreamBuilder: %s\n", AAudio_convertResultToText(rc));
        return false;
    }
    AAudioStreamBuilder_setDirection(builder, AAUDIO_DIRECTION_OUTPUT);
    AAudioStreamBuilder_setFormat(builder, AAUDIO_FORMAT_PCM_FLOAT);
    AAudioStreamBuilder_setChannelCount(builder, 2);
    AAudioStreamBuilder_setSampleRate(builder, kRate);
    AAudioStreamBuilder_setPerformanceMode(builder, AAUDIO_PERFORMANCE_MODE_LOW_LATENCY);
    AAudioStreamBuilder_setUsage(builder, AAUDIO_USAGE_GAME);
    AAudioStreamBuilder_setContentType(builder, AAUDIO_CONTENT_TYPE_SONIFICATION);
    AAudioStreamBuilder_setDataCallback(builder, data_callback, nullptr);
    AAudioStreamBuilder_setErrorCallback(builder, error_callback, nullptr);
    rc = AAudioStreamBuilder_openStream(builder, &o.stream);
    AAudioStreamBuilder_delete(builder);
    if (rc != AAUDIO_OK) {
        std::fprintf(stderr, "[AUDIO] cannot open AAudio output: %s\n", AAudio_convertResultToText(rc));
        o.stream = nullptr;
        return false;
    }
    // The mixer renders at kRate; a stream that came back at another rate or
    // format would play at the wrong pitch, so it is refused, not used.
    if (AAudioStream_getSampleRate(o.stream) != static_cast<int32_t>(kRate) ||
        AAudioStream_getFormat(o.stream) != AAUDIO_FORMAT_PCM_FLOAT ||
        AAudioStream_getChannelCount(o.stream) != 2) {
        std::fprintf(stderr, "[AUDIO] AAudio granted %d Hz fmt %d ch %d, need %u Hz float stereo\n",
                     AAudioStream_getSampleRate(o.stream), AAudioStream_getFormat(o.stream),
                     AAudioStream_getChannelCount(o.stream), kRate);
        close_stream(o);
        return false;
    }
    rc = AAudioStream_requestStart(o.stream);
    if (rc != AAUDIO_OK) {
        std::fprintf(stderr, "[AUDIO] cannot start AAudio output: %s\n", AAudio_convertResultToText(rc));
        close_stream(o);
        return false;
    }
    std::fprintf(stderr, "[AUDIO] AAudio output, %u Hz stereo, burst %d frames\n", kRate,
                 AAudioStream_getFramesPerBurst(o.stream));
    return true;
}

void reopen_locked(Output& o) {
    close_stream(o);
    if (o.options.clockless) {
        stop_fallback(o);
        return;
    }
    if (!o.options.silent && open_stream(o)) {
        stop_fallback(o);
    } else {
        start_fallback(o);
    }
}

}

void start_output(RenderFn render, const OutputOptions& options) {
    Output& o = out();
    std::lock_guard lock(o.mutex);
    if (render) {
        o.render = render;
    }
    if (o.started) {
        return;
    }
    o.started = true;
    o.options = options;
    std::atexit(finish_output);
    if (!options.capture.empty()) {
        std::lock_guard capture_lock(o.capture.mutex);
        o.capture.file = std::fopen(options.capture.c_str(), "wb");
        if (o.capture.file) {
            write_wav_header(o.capture.file, 0);
            std::fprintf(stderr, "[AUDIO] capturing the mix to %s\n", options.capture.c_str());
        } else {
            std::fprintf(stderr, "[AUDIO] cannot open %s for capture\n", options.capture.c_str());
        }
    }
    if (options.silent) {
        std::fprintf(stderr, "[AUDIO] silent output; mixing against the system clock\n");
    }
    reopen_locked(o);
}

void finish_output() {
    Output& o = out();
    {
        std::lock_guard lock(o.mutex);
        close_stream(o);
        stop_fallback(o);
    }
    Capture& c = o.capture;
    std::lock_guard lock(c.mutex);
    if (c.file) {
        write_wav_header(c.file, c.frames);
        std::fclose(c.file);
        c.file = nullptr;
        std::fprintf(stderr, "[AUDIO] captured %.1f s of audio\n", static_cast<double>(c.frames) / kRate);
    }
}

uint32_t output_rate() { return kRate; }

OutputOptions default_options() {
    return {settings().silent_audio, settings().audio_clockless, settings().audio_capture};
}

}
