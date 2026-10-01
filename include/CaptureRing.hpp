#pragma once
#include <miniaudio.h>
#include <cstring>

// Single producer. Retry a ring wrap, never wait for the consumer when full.
namespace capture_ring {
struct WriteResult { ma_uint32 written = 0; bool error = false; };
inline WriteResult write(ma_pcm_rb* rb, const float* input, ma_uint32 frames) {
    WriteResult result;
    if (!input) { result.error = true; return result; }
    while (result.written < frames) {
        ma_uint32 n = frames - result.written;
        void* target = nullptr;
        if (ma_pcm_rb_acquire_write(rb, &n, &target) != MA_SUCCESS) { result.error = true; break; }
        if (!n) break;
        if (!target) { result.error = true; break; }
        std::memcpy(target, input + result.written, n * sizeof(float));
        if (ma_pcm_rb_commit_write(rb, n) != MA_SUCCESS) { result.error = true; break; }
        result.written += n;
    }
    return result;
}
inline ma_uint32 read(ma_pcm_rb* rb, float* output, ma_uint32 requested, bool& error) {
    error = false;
    if (!output) { error = true; return 0; }
    void* source = nullptr;
    ma_uint32 n = requested;
    if (ma_pcm_rb_acquire_read(rb, &n, &source) != MA_SUCCESS) { error = true; return 0; }
    if (!n) return 0;
    if (!source) { error = true; return 0; }
    std::memcpy(output, source, n * sizeof(float));
    if (ma_pcm_rb_commit_read(rb, n) != MA_SUCCESS) { error = true; return 0; }
    return n;
}
} // namespace capture_ring
