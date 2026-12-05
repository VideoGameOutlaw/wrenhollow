// Records a boids run for the web page: entity rows as packed int16 values
// (frames.bin) and per-frame stats, system timings and archetype layout
// (meta.json).
#include <algorithm>
#include <cstdio>
#include <string>
#include <sys/stat.h>
#include <vector>

#include "sim/scene.hpp"
#include "wh/serialize.hpp"

namespace {

constexpr int kFields = 11;
constexpr int kStride = 2;  // record every second simulated frame

std::int16_t q16(float v) { return std::int16_t(std::clamp(v, -32767.0f, 32767.0f)); }

std::string json_str(const std::string& s) { return "\"" + s + "\""; }

}  // namespace

int run_record(const std::string& out_dir, int frames, int threads) {
    using namespace wh;
    using namespace sim;
    mkdir(out_dir.c_str(), 0755);
    auto scene = make_boids(1, 500);
    World& w = scene->world;
    JobPool pool(unsigned(std::max(1, threads)));
    std::vector<std::int16_t> bin;
    std::string frames_json;

    const Schedule& sch = scene->schedule;
    std::string systems = "[";
    for (std::size_t i = 0; i < sch.size(); ++i) {
        const SystemDesc& d = sch.system(i);
        auto names = [&](const std::vector<const void*>& tags) {
            std::string s = "[";
            for (std::size_t k = 0; k < tags.size(); ++k) s += (k ? "," : "") + json_str(w.name_of_tag(tags[k]));
            return s + "]";
        };
        std::string succ = "[";
        for (std::size_t k = 0; k < sch.successors()[i].size(); ++k)
            succ += (k ? "," : "") + std::to_string(sch.successors()[i][k]);
        systems += std::string(i ? "," : "") + "{\"name\":" + json_str(d.name) + ",\"reads\":" + names(d.reads) +
                   ",\"writes\":" + names(d.writes) + ",\"succ\":" + succ + "]}";
    }
    systems += "]";

    Query<Read<Position>, Opt<Velocity>, Opt<Prey>, Opt<Predator>, Opt<Steer>> movers(w);
    Query<Read<GlobalTransform>, Read<Fin>> fins(w);
    int recorded = 0;
    for (int f = 1; f <= frames; ++f) {
        scene->step(&pool);
        if (f % kStride != 0) continue;
        std::size_t offset = bin.size() / kFields;
        auto push = [&](int kind, Entity e, float x, float y, float vx, float vy, float a, float b) {
            EntityLocation loc = w.location(e);
            std::int16_t row[kFields] = {std::int16_t(kind), std::int16_t(e.index), std::int16_t(e.gen), q16(x * 10),
                                         q16(y * 10), q16(vx * 10), q16(vy * 10), q16(a * 10), q16(b),
                                         std::int16_t(loc.arch), std::int16_t(loc.row)};
            bin.insert(bin.end(), row, row + kFields);
        };
        movers.each([&](Entity e, const Position& p, const Velocity* v, const Prey* py, const Predator* pr, const Steer* s) {
            float vx = v ? v->x : 0, vy = v ? v->y : 0;
            if (py) push(0, e, p.x, p.y, vx, vy, py->age, s ? float(s->neighbors) : 0);
            if (pr) push(1, e, p.x, p.y, vx, vy, pr->energy, float(pr->kills));
        });
        fins.each([&](Entity e, const GlobalTransform& g, const Fin& fin) { push(2, e, g.t.x, g.t.y, 0, 0, 0, float(fin.side)); });
        std::size_t count = bin.size() / kFields - offset;

        const EcoStats& st = w.res<EcoStats>();
        std::string timings = "[";
        for (std::size_t i = 0; i < sch.size(); ++i) {
            char b[32];
            std::snprintf(b, sizeof b, "%s%.1f", i ? "," : "", sch.timings_us()[i]);
            timings += b;
        }
        timings += "]";
        std::string arch = "[";
        for (std::size_t a = 0; a < w.archetype_count(); ++a) {
            const Archetype& at = w.archetype(a);
            std::string sig = "[", chunks = "[";
            for (std::size_t k = 0; k < at.signature().size(); ++k)
                sig += (k ? "," : "") + json_str(w.component_infos()[at.signature()[k]].name);
            for (std::size_t c = 0; c < at.chunk_count(); ++c) chunks += (c ? "," : "") + std::to_string(at.chunk(c).count);
            arch += std::string(a ? "," : "") + "{\"sig\":" + sig + "],\"cap\":" + std::to_string(at.chunk_capacity()) +
                    ",\"chunks\":" + chunks + "]}";
        }
        arch += "]";
        char head[256];
        std::snprintf(head, sizeof head,
                      "{\"frame\":%d,\"offset\":%zu,\"count\":%zu,\"prey\":%u,\"predators\":%u,\"born\":%u,\"eaten\":%u,"
                      "\"old\":%u,\"starved\":%u,\"commands_us\":%.1f,",
                      f, offset, count, st.prey, st.predators, st.counts[0], st.counts[1], st.counts[2], st.counts[4],
                      sch.commands_us());
        frames_json += std::string(recorded ? ",\n" : "") + head + "\"timings\":" + timings + ",\"arch\":" + arch + "}";
        ++recorded;
    }
    std::string meta = "{\"width\":" + std::to_string(int(scene->width)) + ",\"height\":" + std::to_string(int(scene->height)) +
                       ",\"threads\":" + std::to_string(pool.threads()) + ",\"stride\":" + std::to_string(kStride) +
                       ",\"fields\":" + std::to_string(kFields) + ",\"hash\":\"" +
                       [&] {
                           char h[20];
                           std::snprintf(h, sizeof h, "%016llx", (unsigned long long)world_hash(w));
                           return std::string(h);
                       }() +
                       "\",\"systems\":" + systems + ",\"frames\":[\n" + frames_json + "]}\n";
    std::string bin_path = out_dir + "/frames.bin", meta_path = out_dir + "/meta.json";
    std::FILE* fb = std::fopen(bin_path.c_str(), "wb");
    std::FILE* fm = std::fopen(meta_path.c_str(), "wb");
    if (!fb || !fm) {
        std::fprintf(stderr, "cannot write into %s\n", out_dir.c_str());
        return 1;
    }
    // Little-endian int16 regardless of host order.
    std::vector<unsigned char> le(bin.size() * 2);
    for (std::size_t i = 0; i < bin.size(); ++i) {
        auto u = std::uint16_t(bin[i]);
        le[2 * i] = std::uint8_t(u & 0xff);
        le[2 * i + 1] = std::uint8_t(u >> 8);
    }
    std::fwrite(le.data(), 1, le.size(), fb);
    std::fwrite(meta.data(), 1, meta.size(), fm);
    std::fclose(fb);
    std::fclose(fm);
    std::printf("recorded %d frames, %zu bytes of rows, into %s\n", recorded, le.size(), out_dir.c_str());
    return 0;
}
