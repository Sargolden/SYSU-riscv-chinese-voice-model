#define MINIAUDIO_IMPLEMENTATION
#define MA_NO_DEVICE_IO
#define MA_NO_DECODING
#define MA_NO_ENCODING
#define MA_NO_RESOURCE_MANAGER
#define MA_NO_NODE_GRAPH
#define MA_NO_ENGINE
#include "CaptureRing.hpp"
#include <cassert>
#include <iostream>
int main() {
    ma_pcm_rb rb;
    assert(ma_pcm_rb_init(ma_format_f32, 1, 8, nullptr, nullptr, &rb) == MA_SUCCESS);
    const float first[] = {0,1,2,3,4,5}, second[] = {6,7,8,9,10,11};
    auto w = capture_ring::write(&rb, first, 6);
    assert(!w.error && w.written == 6);
    float out[8]{}; bool error = false;
    assert(capture_ring::read(&rb, out, 5, error) == 5 && !error);
    for (int i=0;i<5;++i) assert(out[i] == i);
    w = capture_ring::write(&rb, second, 6); // Wrap at index 8; must not lose the final 4.
    assert(!w.error && w.written == 6);
    unsigned read = 0;
    while (read < 7) {
        unsigned n = capture_ring::read(&rb, out + read, 7 - read, error);
        assert(!error && n); read += n;
    }
    for (int i=0;i<7;++i) assert(out[i] == i+5);
    assert(capture_ring::read(&rb, out, 1, error) == 0 && !error);
    const float ten[] = {0,1,2,3,4,5,6,7,8,9};
    w = capture_ring::write(&rb, ten, 10); // Full ring, bounded return; 2 explicitly dropped.
    assert(!w.error && w.written == 8);
    assert(capture_ring::write(&rb, ten, 1).written == 0);
    assert(capture_ring::write(&rb, nullptr, 2).error);
    assert(capture_ring::read(nullptr, out, 1, error) == 0 && error);
    assert(capture_ring::read(&rb, nullptr, 1, error) == 0 && error);
    ma_pcm_rb_uninit(&rb);
    std::cout << "PASS ring wrap/full/null/error and sample order\n";
}
