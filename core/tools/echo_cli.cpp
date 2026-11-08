// echo-cli: build an index from audio files, and search it.
//
//   echo-cli index --list files.txt --out index.bin [--threads N] [--dump prints.bin]
//       one audio path per line; track ids are line numbers from 0 (lines that fail to decode
//       still take their id, with no hashes, so ids always match the list)
//   echo-cli query --index index.bin [--speed] file...
//   echo-cli fingerprint file
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

#include "decode.hpp"
#include "dsp.hpp"
#include "echo.h"
#include "fingerprint.hpp"
#include "index.hpp"

namespace {

std::string arg(int argc, char** argv, const char* key, const char* def) {
    for (int i = 2; i + 1 < argc; i++)
        if (std::strcmp(argv[i], key) == 0) return argv[i + 1];
    return def;
}

bool flag(int argc, char** argv, const char* key) {
    for (int i = 2; i < argc; i++)
        if (std::strcmp(argv[i], key) == 0) return true;
    return false;
}

double now() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

int build(int argc, char** argv) {
    std::ifstream list(arg(argc, argv, "--list", ""));
    const std::string out = arg(argc, argv, "--out", "index.bin");
    if (!list) {
        std::fprintf(stderr, "--list: cannot read\n");
        return 2;
    }
    std::vector<std::string> files;
    for (std::string line; std::getline(list, line);) {
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
        if (!line.empty()) files.push_back(line);
    }
    const int threads = std::max(1, std::stoi(arg(argc, argv, "--threads", std::to_string(std::thread::hardware_concurrency()).c_str())));
    std::vector<std::vector<echo_hash>> prints(files.size());
    std::vector<double> seconds(files.size(), 0);
    std::atomic<size_t> next{0}, failed{0};
    const double t0 = now();
    std::vector<std::thread> pool;
    for (int t = 0; t < threads; t++)
        pool.emplace_back([&] {
            for (size_t i; (i = next++) < files.size();) {
                std::vector<float> pcm;
                double rate = 0;
                if (!echo::decode_file(files[i], pcm, rate) || rate <= 0) {
                    failed++;
                    continue;
                }
                seconds[i] = pcm.size() / rate;
                prints[i] = echo::fingerprint(pcm.data(), static_cast<int64_t>(pcm.size()), rate);
                if (i % 500 == 0) std::fprintf(stderr, "  %zu / %zu\n", i, files.size());
            }
        });
    for (auto& th : pool) th.join();
    const double t1 = now();
    // Optionally keep every track's fingerprint (count, then hashes) and duration, for tools that
    // rebuild indexes without decoding the audio again.
    const std::string dump = arg(argc, argv, "--dump", "");
    if (!dump.empty()) {
        FILE* f = std::fopen(dump.c_str(), "wb");
        if (!f) {
            std::fprintf(stderr, "cannot write %s\n", dump.c_str());
            return 1;
        }
        const uint32_t n = static_cast<uint32_t>(files.size());
        std::fwrite(&n, 4, 1, f);
        for (size_t i = 0; i < files.size(); i++) {
            const uint32_t k = static_cast<uint32_t>(prints[i].size());
            const float secs = static_cast<float>(seconds[i]);
            std::fwrite(&k, 4, 1, f);
            std::fwrite(&secs, 4, 1, f);
            std::fwrite(prints[i].data(), sizeof(echo_hash), k, f);
        }
        std::fclose(f);
    }
    echo::Builder b;
    double audio = 0;
    size_t hashes = 0;
    for (size_t i = 0; i < files.size(); i++) {
        b.add(prints[i].data(), static_cast<int64_t>(prints[i].size()));
        audio += seconds[i];
        hashes += prints[i].size();
        std::vector<echo_hash>().swap(prints[i]);
    }
    const echo::Index ix = b.finish();
    if (!ix.save(out)) {
        std::fprintf(stderr, "cannot write %s\n", out.c_str());
        return 1;
    }
    std::printf("{\"tracks\": %zu, \"failed\": %zu, \"audio_hours\": %.2f, \"hashes\": %zu, \"postings\": %zu, \"hashes_per_second\": %.1f, "
                "\"fingerprint_seconds\": %.1f, \"index_seconds\": %.1f, \"threads\": %d}\n",
                files.size(), failed.load(), audio / 3600, hashes, ix.postings.size(), hashes / std::max(audio, 1e-9), t1 - t0, now() - t1, threads);
    return 0;
}

int query(int argc, char** argv) {
    echo_index* ix = echo_index_load(arg(argc, argv, "--index", "index.bin").c_str());
    if (!ix) {
        std::fprintf(stderr, "cannot load index\n");
        return 1;
    }
    const bool speed = flag(argc, argv, "--speed");
    for (int i = 2; i < argc; i++) {
        if (argv[i][0] == '-') {
            if (std::strcmp(argv[i], "--index") == 0) i++;
            continue;
        }
        float* pcm = nullptr;
        double rate = 0;
        const int64_t n = echo_decode(argv[i], &pcm, &rate);
        echo_match m[5];
        const double t = now();
        const int k = n ? echo_query(ix, pcm, n, rate, speed, m, 5) : 0;
        const double ms = (now() - t) * 1000;
        std::printf("%s: %.1f ms", argv[i], ms);
        for (int j = 0; j < k; j++) std::printf("  [track %u score %u at %.1f s, speed %.2f]", m[j].track, m[j].score, m[j].offset, m[j].speed);
        std::printf("\n");
        echo_free(pcm);
    }
    echo_index_free(ix);
    return 0;
}

int fingerprint(int argc, char** argv) {
    if (argc < 3) return 2;
    std::vector<float> pcm;
    double rate = 0;
    if (!echo::decode_file(argv[2], pcm, rate)) {
        std::fprintf(stderr, "cannot decode %s\n", argv[2]);
        return 1;
    }
    const double t0 = now();
    std::vector<float> x8 = echo::resample(pcm.data(), static_cast<int64_t>(pcm.size()), rate, echo::kRate);
    const double t1 = now();
    int frames = 0;
    (void)echo::spectrogram(x8, frames);
    const double t2 = now();
    const auto p = echo::peaks(x8);
    const double t3 = now();
    const auto h = echo::hashes(p);
    const double t4 = now();
    std::printf("{\"seconds\": %.2f, \"rate\": %.0f, \"peaks\": %zu, \"hashes\": %zu, \"ms\": {\"resample\": %.1f, \"spectrogram\": %.1f, "
                "\"peaks_with_spectrogram\": %.1f, \"pairs\": %.1f}}\n",
                pcm.size() / rate, rate, p.size(), h.size(), (t1 - t0) * 1e3, (t2 - t1) * 1e3, (t3 - t2) * 1e3, (t4 - t3) * 1e3);
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "usage: echo-cli index|query|fingerprint ...\n");
        return 2;
    }
    const std::string cmd = argv[1];
    if (cmd == "index") return build(argc, argv);
    if (cmd == "query") return query(argc, argv);
    if (cmd == "fingerprint") return fingerprint(argc, argv);
    std::fprintf(stderr, "unknown command %s\n", cmd.c_str());
    return 2;
}
