#include "WavIO.hpp"
#include <iostream>
#include <limits>
int main(int argc, char** argv) try {
    if (argc != 3) return 3;
    if (std::string(argv[1]) == "write") {
        wav::Capture capture(5);
        const float v[] = {-1, -.5f, .5f, 1, std::numeric_limits<float>::quiet_NaN(), 0};
        capture.append(v, 6);
        if (capture.size() != 5 || capture.nonfinite() != 1 || capture.clipped() != 1) return 4;
        capture.save(argv[2]);
    } else {
        const auto samples = wav::read16kMono(argv[2]);
        std::cout << samples.size();
        for (size_t i = 0; i < std::min<size_t>(samples.size(), 5); ++i) std::cout << ' ' << samples[i];
        std::cout << '\n';
    }
    return 0;
} catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 2; }
