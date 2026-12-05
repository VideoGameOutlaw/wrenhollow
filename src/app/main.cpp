// wrenhollow command line: run a scene, benchmark, or record the web replay.
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <sys/stat.h>

#include "gfx/png.hpp"
#include "sim/scene.hpp"
#include "wh/serialize.hpp"

int run_bench(bool quick);
int run_record(const std::string& out_dir, int frames, int threads);

namespace {

int usage() {
    std::fprintf(stderr,
                 "usage:\n"
                 "  wrenhollow sim [--scene boids|physics] [--frames N] [--threads T] [--seed S]\n"
                 "                 [--count N] [--png DIR] [--png-every K] [--save FILE]\n"
                 "  wrenhollow bench [--quick]\n"
                 "  wrenhollow record [--out DIR] [--frames N] [--threads T]\n");
    return 2;
}

std::map<std::string, std::string> parse(int argc, char** argv, int first) {
    std::map<std::string, std::string> opts;
    for (int i = first; i < argc; ++i) {
        std::string a = argv[i];
        if (a.rfind("--", 0) != 0) {
            opts["?"] = a;
            continue;
        }
        if (i + 1 < argc && std::strncmp(argv[i + 1], "--", 2) != 0) {
            opts[a.substr(2)] = argv[++i];
        } else {
            opts[a.substr(2)] = "1";
        }
    }
    return opts;
}

std::string get(const std::map<std::string, std::string>& o, const char* k, const char* def) {
    auto it = o.find(k);
    return it == o.end() ? def : it->second;
}

int run_sim(const std::map<std::string, std::string>& o) {
    std::string scene_name = get(o, "scene", "boids");
    int frames = std::atoi(get(o, "frames", "300").c_str());
    int threads = std::atoi(get(o, "threads", "4").c_str());
    auto seed = std::strtoull(get(o, "seed", "1").c_str(), nullptr, 10);
    int count = std::atoi(get(o, "count", "0").c_str());
    std::string png_dir = get(o, "png", "");
    int every = std::max(1, std::atoi(get(o, "png-every", "30").c_str()));
    if (frames < 0 || threads < 1) return usage();

    auto scene = sim::make_scene(scene_name, seed, count);
    wh::JobPool pool{unsigned(threads)};
    if (!png_dir.empty()) mkdir(png_dir.c_str(), 0755);
    auto t0 = std::chrono::steady_clock::now();
    for (int f = 1; f <= frames; ++f) {
        scene->step(&pool);
        if (!png_dir.empty() && (f % every == 0 || f == frames)) {
            gfx::Image img(int(scene->width), int(scene->height));
            scene->render(img);
            char name[64];
            std::snprintf(name, sizeof name, "/%s_%04d.png", scene_name.c_str(), f);
            if (!gfx::write_png(png_dir + name, img.width(), img.height(), img.rgb())) {
                std::fprintf(stderr, "cannot write %s%s\n", png_dir.c_str(), name);
                return 1;
            }
        }
        if (f % 100 == 0) std::printf("frame %d: %s\n", f, scene->status().c_str());
    }
    double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    std::string bad = scene->world.check_invariants();
    if (!bad.empty()) {
        std::fprintf(stderr, "invariant broken: %s\n", bad.c_str());
        return 1;
    }
    std::printf("%s: %d frames on %d threads in %.1f ms (%.3f ms/frame)\n", scene_name.c_str(), frames, threads, ms,
                frames ? ms / frames : 0.0);
    std::printf("entities %u archetypes %zu\n", scene->world.entity_count(), scene->world.archetype_count());
    std::printf("world hash %016llx\n", (unsigned long long)wh::world_hash(scene->world));
    std::string save = get(o, "save", "");
    if (!save.empty()) {
        auto bytes = wh::save_world(scene->world);
        std::FILE* f = std::fopen(save.c_str(), "wb");
        if (!f || std::fwrite(bytes.data(), 1, bytes.size(), f) != bytes.size()) return 1;
        std::fclose(f);
        std::printf("saved %zu bytes to %s\n", bytes.size(), save.c_str());
    }
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) return usage();
    std::string cmd = argv[1];
    auto o = parse(argc, argv, 2);
    if (o.count("?")) return usage();
    try {
        if (cmd == "sim") return run_sim(o);
        if (cmd == "bench") return run_bench(o.count("quick") > 0);
        if (cmd == "record")
            return run_record(get(o, "out", "web/dist"), std::atoi(get(o, "frames", "300").c_str()),
                              std::atoi(get(o, "threads", "4").c_str()));
    } catch (const std::exception& e) {
        std::fprintf(stderr, "error: %s\n", e.what());
        return 1;
    }
    return usage();
}
