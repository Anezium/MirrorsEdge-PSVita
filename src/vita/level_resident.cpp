#include "vita/level_resident.h"
#include "vita/scene_order.h"
#include "vita/me_scene_material.h"
#include "vita/beam_sides.h"
#include "core/cache_hash.h"
#include "core/engine_clock.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#ifdef __vita__
#include "core/native_thread.h"
#include "core/thread_layout.h"
#include <psp2/kernel/threadmgr.h>
#endif

namespace amr::vita::levels {
namespace {
uint32_t rounded(uint32_t n, uint32_t a) { return (n + a-1) & ~(a-1); }
const char* bank(Memory m) {
    return m == Memory::Video ? "cdram" : m == Memory::Contiguous ? "phycont" : "user";
}
struct Reader {
    const uint8_t* p;
    size_t left;
    void read(void* out, size_t n) {
        if (n > left) throw std::runtime_error("truncated chunk metadata");
        std::memcpy(out, p, n);
        p += n;
        left -= n;
    }
    template<class T> void scalar(T& value) { read(&value, sizeof value); }
    uint32_t count() {
        uint32_t n;
        scalar(n);
        if (n > 65535) throw std::runtime_error("bad chunk count");
        return n;
    }
    void text(std::string& value) {
        value.resize(count());
        read(value.data(), value.size());
    }
    void text(LevelTexts& texts) {
        const size_t n = count();
        if (n > left) throw std::runtime_error("truncated chunk metadata");
        texts.add(p, n);
        p += n;
        left -= n;
    }
};

bool decode(char version, const Level& l, const std::vector<uint8_t>& meta, const uint8_t* payload,
            const uint8_t* vertices, void* index, const SceneLodOptions& options, Chunk& chunk) {
    static_assert(sizeof(SceneLodCluster) == 72 && sizeof(SceneDraw) == 32, "VLP1 records");
    const bool relative = version != '1';
    Reader r{meta.data(), meta.size()};
    auto& scene = chunk.scene;
    scene.draws.resize(r.count());
    scene.materials.resize(r.count());
    scene.bindings.resize(r.count());
    scene.lightmaps.resize(r.count());
    std::vector<float> centers(scene.draws.size()*3);
    std::vector<uint32_t> logical(version == '3' ? scene.draws.size() : 0);
    auto valid = [](int v, size_t n) { return v == -1 || (v >= 0 && size_t(v) < n); };
    for (size_t i = 0; i < scene.draws.size(); ++i) {
        auto& d = scene.draws[i];
        r.scalar(d);
        r.read(centers.data()+i*3, 12);
        if (version == '3') r.scalar(logical[i]);
        if (uint64_t(d.first_vertex)+d.vertex_count > l.vertices.bytes/24 ||
            uint64_t(d.first_index)+d.index_count > l.indices.bytes/2 ||
            !valid(d.binding_index, scene.bindings.size()) || !valid(d.material_index, scene.materials.size()) ||
            !valid(d.lightmap_index, scene.lightmaps.size())) return false;
    }
    if (!display_apart) {
        chunk.texts.ends.reserve(scene.materials.size()*2 + scene.bindings.size()*3);
        // What is left are the texts, their lengths and the numbers read below.
        const size_t numbers = scene.materials.size()*28 + scene.bindings.size()*76 + scene.lightmaps.size()*4;
        chunk.texts.bytes.reserve(r.left - std::min(r.left, numbers));
    }
    const auto text = [&](std::string& value) { display_apart ? r.text(value) : r.text(chunk.texts); };
    for (auto& m : scene.materials) {
        r.scalar(m.texture_index);
        r.scalar(m.flags);
        r.scalar(m.loi_color);
        text(m.name);
        text(m.runner_actor);
        if (!valid(m.texture_index, l.count)) return false;
    }
    for (auto& b : scene.bindings) {
        text(b.actor);
        text(b.component);
        text(b.level);
        r.scalar(b.baked_actor);
    }
    for (auto& lm : scene.lightmaps) {
        r.scalar(lm.texture_index);
        if (!valid(lm.texture_index, l.count)) return false;
    }
    if (r.left) return false;
    auto* groups = reinterpret_cast<const uint32_t*>(payload);
    auto* clusters = reinterpret_cast<const SceneLodCluster*>(groups+l.groups);
    auto* words = reinterpret_cast<const uint32_t*>(clusters+l.clusters);
    auto* local = reinterpret_cast<const uint16_t*>(clusters+l.clusters);
    auto* exact = reinterpret_cast<const uint8_t*>(words) + (relative ? 2 : 4)*l.words;
    for (unsigned g = 0; g < l.groups; ++g)
        if (groups[g] >= scene.draws.size()) return false;
    for (unsigned j = 0; j < l.clusters; ++j) {
        const auto& c = clusters[j];
        if (c.draw >= scene.draws.size() || c.group >= l.groups) return false;
        const auto& d = scene.draws[c.draw];
        for (int k = 0; k < 3; ++k) {
            if (c.count[k] % 3 || c.count[k] > c.count[0] || uint64_t(c.first[k])+c.count[k] > l.words)
                return false;
            for (unsigned p = 0; p < c.count[k]; ++p)
                if ((relative ? local[c.first[k]+p] : words[c.first[k]+p] - d.first_vertex) >= d.vertex_count) return false;
        }
    }
    const auto start = std::chrono::steady_clock::now();
    BeamSides sides(scene.draws, scene.materials, reinterpret_cast<const SceneVertex*>(vertices));
    for (unsigned j = 0; sides.beams() && j < l.clusters; ++j) {
        const auto& c = clusters[j];
        for (int k = 0; k < 3; ++k) sides.add(c.draw, c.count[k], [&](unsigned p) -> uint32_t {
            return relative ? local[c.first[k]+p] : words[c.first[k]+p] - scene.draws[c.draw].first_vertex;
        });
    }
    chunk.beams = unsigned(sides.beams());
    chunk.dark_behind = sides.mark(scene.draws);
    chunk.sides_us = unsigned(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-start).count());
    return chunk.stream.reset_view({{groups,l.groups}, {clusters,l.clusters}, {words,relative ? 0u : l.words},
                                    {exact,l.groups}, {local,relative ? l.words : 0u}},
                                   scene.draws, &centers, options, index, l.indices.bytes, std::move(logical));
}
} // namespace

Pools::~Pools() {
    for (auto& b : blocks_) allocator_.give(b);
}

bool Pools::allocate(unsigned pool, uint32_t first, uint32_t bytes, Memory memory) {
    if (!bytes) return true;
    Block block{pool, first, bytes, memory};
    if (!allocator_.take(block)) return false;
    blocks_.push_back(block);
    return true;
}

bool Pools::init(const Header& h, size_t video_limit, bool phy_lights, Log log) {
    if (!blocks_.empty()) return false;
    blocks_.reserve(6 + h.capacity[Light]/page_size);
    const auto* cap = h.capacity;
    const uint32_t fixed = rounded(cap[Index], MiB/4) + rounded(cap[Texture], MiB/4);
    if (fixed > video_limit || !allocate(Vertex, 0, cap[Vertex], Memory::User) ||
        !allocate(Index, 0, cap[Index], Memory::Video) || !allocate(Texture, 0, cap[Texture], Memory::Video))
        return false;
    video_limit -= fixed;
    const auto first = std::min(cap[Lod], lod_split);
    if (!allocate(Lod, 0, first, Memory::Contiguous) && !allocate(Lod, 0, first, Memory::User)) return false;
    if (!allocate(Lod, first, cap[Lod]-first, Memory::User)) return false;
    for (uint32_t p = 0; p < cap[Light]; p += page_size) {
        const auto bytes = std::min(page_size, cap[Light]-p);
        auto video = rounded(bytes, MiB/4);
        if (video <= video_limit && allocate(Light, p, bytes, Memory::Video)) video_limit -= video;
        else if (!(phy_lights && allocate(Light, p, bytes, Memory::Contiguous)) &&
                 !allocate(Light, p, bytes, Memory::User)) return false;
    }
    if (log) {
        char line[160];
        for (const auto& b : blocks_) {
            std::snprintf(line, sizeof line, "stream_pool pool=%u offset=%u bytes=%u reserved=%u bank=%s",
                          b.pool, b.start, b.bytes, b.reserved(), bank(b.memory));
            log(line);
        }
    }
    return true;
}

const Block* Pools::find(unsigned pool, Span s) const {
    for (const auto& b : blocks_)
        if (pool == b.pool && s.start >= b.start && uint64_t(s.start)+s.bytes <= b.start+b.bytes) return &b;
    return nullptr;
}

uint8_t* Pools::address(unsigned pool, Span s) const {
    auto* b = find(pool, s);
    return b ? b->base + (s.start-b->start) : nullptr;
}

Memory Pools::placement(unsigned pool, Span s) const { return find(pool, s)->memory; }

bool Pools::claim(unsigned pool, Span s) {
    if (!s.bytes || !find(pool, s)) return false;
    auto& map = occupied_[pool];
    auto it = map.lower_bound(s.start);
    if ((it != map.end() && it->first < s.end()) || (it != map.begin() && std::prev(it)->second > s.start))
        return false;
    map.emplace(s.start, s.end());
    return true;
}

// A missed trigger can bring two levels with aliased offsets together. Keep the
// directory alignments and never cross a light page or a physical LOD segment.
bool Pools::claim_free(unsigned pool, Span& s) {
    const uint32_t align = pool == Vertex ? 192 : pool == Index ? 16 : 64;
    const auto& used = occupied_[pool];
    for (const auto& block : blocks_) {
        if (block.pool != pool) continue;
        const uint32_t end = block.start + block.bytes;
        auto it = used.lower_bound(block.start);
        uint32_t at = block.start;
        for (;;) {
            at = (at + align - 1) / align * align;
            const bool last = it == used.end() || it->first >= end;
            const auto next = last ? end : it->first;
            if (at <= next && s.bytes <= next - at) {
                s.start = at;
                return claim(pool, s);
            }
            if (last) break;
            at = it++->second;
        }
    }
    return false;
}

void Pools::release(unsigned pool, Span s) { occupied_[pool].erase(s.start); }

size_t Pools::largest(unsigned pool) const {
    uint32_t best = 0;
    for (const auto& b : blocks_) {
        if (b.pool != pool) continue;
        uint32_t at = b.start;
        for (auto [a, end] : occupied_[pool]) {
            if (a < b.start || a >= b.start+b.bytes) continue;
            best = std::max(best, a-at);
            at = end;
        }
        best = std::max(best, b.start+b.bytes-at);
    }
    return best;
}

size_t Pools::used(unsigned pool) const {
    size_t result = 0;
    for (auto [a, b] : occupied_[pool]) result += b-a;
    return result;
}

Resident::~Resident() {
    if (job_) {
        std::string ignored;
        join(true, ignored);
    }
}

bool Resident::open(const std::string& path, size_t video_limit, bool phy_lights,
                    const SceneLodOptions& options, Log log, std::string& why) {
    if (SceneStorage::active_blocks()) {
        why = "zone arrays still own kernel blocks";
        return false;
    }
    if (!options.enabled || !options.index16 || !dir_.open(path, why)) return false;
    path_ = path;
    log_ = log;
    options_ = options;
    if (!pools_.init(dir_.header, video_limit, phy_lights, log)) {
        why = "stream pool allocation failed";
        return false;
    }
    chunks_.resize(dir_.levels.size());
    failed_.resize(dir_.levels.size());
    refs_.resize(dir_.images.size());
    for (unsigned i = 0; i < chunks_.size(); ++i) by_name_[dir_.levels[i].name] = i;
    image_spans_.resize(dir_.images.size());
    return true;
}

bool Resident::load(Chunk& chunk) {
    const auto& l = dir_.levels[chunk.level];
    auto close = [](FILE* f) { std::fclose(f); };
    std::unique_ptr<FILE, decltype(close)> file(std::fopen(path_.c_str(), "rb"), close);
    if (!file) return false;
    std::setvbuf(file.get(), nullptr, _IONBF, 0);
    auto read = [&](Span s, uint8_t* p) {
        if (!p || std::fseek(file.get(), s.file, SEEK_SET)) return false;
        for (uint32_t at = 0; at < s.bytes;) {
            const size_t n = std::min(s.bytes-at, 128u*1024);
            if (cancel_.load() || std::fread(p+at, 1, n, file.get()) != n) return false;
            at += n;
        }
        return true;
    };
    mark_.read = mark_.decoded = 0;
    std::vector<uint8_t> meta(l.metadata.bytes);
    auto* lod = pools_.address(Lod, chunk.lod);
    if (!read(l.metadata, meta.data()) || !read(l.vertices, pools_.address(Vertex, chunk.vertices)) ||
        !read(l.lod, lod)) return false;
    mark_.read = engine_clock_us();
    CacheHash hash;
    hash.update(meta.data(), meta.size());
    hash.update(lod, l.lod.bytes);
    if (hash.digest() != l.checksum || !decode(dir_.header.version, l, meta, lod, pools_.address(Vertex, chunk.vertices),
                                             pools_.address(Index, chunk.indices), options_, chunk))
        return false;
    mark_.decoded = engine_clock_us();
    for (auto i : fresh_)
        if (!read(dir_.images[i].span, image_data(i))) return false;
    return true;
}

void Resident::work() {
    mark_ = {};
    mark_.start = ThreadMark::now();
    mark_.begin = engine_clock_us();
    if (before_read) before_read();
    try {
        if (!load(*job_)) read_error_ = "incomplete level read";
    } catch (const std::exception& e) { read_error_ = e.what(); }
    mark_.end = engine_clock_us();
    mark_.finish = ThreadMark::now();
    done_.store(true);
}

#ifdef __vita__
int Resident::entry(unsigned, void* arg) {
    NativeThreadScope thread;
    (*static_cast<Resident**>(arg))->work();
    return 0;
}
#endif

bool Resident::start(unsigned i, std::string& why, LevelStreamGate::Ticket request, bool fallback) {
    const auto& l = dir_.levels[i];
    auto chunk = std::make_unique<Chunk>();
    chunk->level = i;
    chunk->game_owned = request != 0;
    chunk->ticket = request ? request : local_.request(l.name);
    if (!l.vertices.bytes) {
        chunk->complete = true;
        (request ? *chapter_ : local_).display_ready(chunk->ticket);
        chunks_[i] = std::move(chunk);
        return true;
    }
    fresh_.clear();
    std::vector<std::pair<unsigned, Span>> claimed;
    auto claim = [&](unsigned pool, Span& s) {
        if (!pools_.claim(pool, s) && !(fallback && pools_.claim_free(pool, s))) return false;
        claimed.emplace_back(pool, s);
        return true;
    };
    chunk->vertices = l.vertices;
    chunk->indices = l.indices;
    chunk->lod = l.lod;
    bool ok = claim(Vertex, chunk->vertices) && claim(Index, chunk->indices) && claim(Lod, chunk->lod);
    unsigned count = 0;
    while (ok && count < l.count) {
        const auto id = dir_.refs[l.first + count];
        const auto& img = dir_.images[id];
        if (!refs_[id]) {
            image_spans_[id] = img.span;
            if (!claim(img.light ? Light : Texture, image_spans_[id])) { ok = false; break; }
            fresh_.push_back(id);
        }
        ++refs_[id];
        ++count;
    }
    if (!ok) {
        for (auto& pair : claimed) pools_.release(pair.first, pair.second);
        for (unsigned j = 0; j < count; ++j) --refs_[dir_.refs[l.first+j]];
        if (!request) local_.cancel(chunk->ticket);
        why = std::string("full display pool at ") + l.name;
        return false;
    }
    if (fallback && log_) log_((std::string("stream_relocated level=") + l.name).c_str());
    job_ = chunk.get();
    chunks_[i] = std::move(chunk);
    read_error_.clear();
    cancel_.store(false);
    done_.store(false);
    ++reads_;
#ifdef __vita__
    worker_ = create_thread(ThreadRole::LevelDisplay, entry, 128*1024);
    auto* self = this;
    if (worker_ >= 0 && sceKernelStartThread(worker_, sizeof self, &self) >= 0) return true;
    if (worker_ >= 0) sceKernelDeleteThread(worker_);
    worker_ = -1;
    work();
#else
    worker_ = std::thread([this] { work(); });
#endif
    return true;
}

bool Resident::join(bool cancel, std::string& why) {
    if (!job_) return true;
    cancel_.store(cancel);
#ifdef __vita__
    if (worker_ >= 0) {
        sceKernelWaitThreadEnd(worker_, nullptr, nullptr);
        sceKernelDeleteThread(worker_);
        worker_ = -1;
    }
#else
    worker_.join();
#endif
    auto* chunk = job_;
    job_ = nullptr;
    const auto& l = dir_.levels[chunk->level];
    if (log_) {
        const auto& m = mark_;
        char line[256];
        std::snprintf(line, sizeof line, "stream_reader level=%s thread=level_display begin_us=%llu read_us=%llu "
                      "decode_us=%llu end_us=%llu run_us=%llu core=%d priority=%d preempted=%u moved=%u", l.name,
                      (unsigned long long)m.begin, (unsigned long long)(m.read ? m.read - m.begin : 0),
                      (unsigned long long)(m.decoded ? m.decoded - m.read : 0), (unsigned long long)m.end,
                      m.finish.run_us - m.start.run_us, m.finish.core, m.finish.priority,
                      m.finish.preempted - m.start.preempted, m.finish.moved - m.start.moved);
        log_(line);
    }
    if (cancel || !read_error_.empty()) {
        if (!cancel) why = std::string(l.name) + ": " + read_error_;
        remove(chunk->level);
        return cancel;
    }
    chunk->complete = true;
    (chunk->game_owned ? *chapter_ : local_).display_ready(chunk->ticket);
    if (log_) {
        unsigned light[3]{};
        for (unsigned j = 0; j < l.count; ++j) {
            const auto id = dir_.refs[l.first+j];
            const auto& img = dir_.images[id];
            if (img.light) light[unsigned(pools_.placement(Light, image_spans_[id]))] += img.span.bytes;
        }
        char line[256];
        std::snprintf(line, sizeof line, "stream_chunk level=%s lod=%u bank=%s light_cdram=%u "
                      "light_phycont=%u light_user=%u new_textures=%u beams=%u dark_behind=%u sides_us=%u", l.name, l.lod.bytes,
                      bank(pools_.placement(Lod, chunk->lod)), light[0], light[1], light[2], unsigned(fresh_.size()),
                      chunk->beams, chunk->dark_behind, chunk->sides_us);
        log_(line);
    }
    return true;
}

void Resident::remove(unsigned i) {
    auto& chunk = chunks_[i];
    if (!chunk->game_owned) {
        if (chunk->published) local_.release(chunk->ticket);
        else local_.cancel(chunk->ticket);
    }
    if (chunk->vertices.bytes) {
        pools_.release(Vertex, chunk->vertices);
        pools_.release(Index, chunk->indices);
        pools_.release(Lod, chunk->lod);
    }
    chunk.reset();
    const auto& l = dir_.levels[i];
    for (unsigned j = 0; j < l.count; ++j) {
        const unsigned id = dir_.refs[l.first+j];
        const auto& img = dir_.images[id];
        if (!--refs_[id]) pools_.release(img.light ? Light : Texture, image_spans_[id]);
    }
}

bool Resident::share_memory(unsigned a, unsigned b) const {
    const auto meet = [](Span x, Span y) { return x.start < y.end() && y.start < x.end(); };
    const auto &l = dir_.levels[a], &r = dir_.levels[b];
    if (!l.vertices.bytes || !r.vertices.bytes) return false;
    const auto& held = *chunks_[b];
    if (meet(l.vertices, held.vertices) || meet(l.indices, held.indices) || meet(l.lod, held.lod)) return true;
    for (unsigned i = 0; i < l.count; ++i)
        for (unsigned j = 0; j < r.count; ++j) {
            const auto m = dir_.refs[l.first+i], n = dir_.refs[r.first+j];
            const auto &x = dir_.images[m], &y = dir_.images[n];
            if (m != n && !x.light == !y.light && meet(x.span, image_spans_[n])) return true;
        }
    return false;
}

void Resident::clear(const Retire& retire) {
    std::string ignored;
    join(true, ignored);
    if (!visible_.empty()) retire();
    visible_.clear();
    std::fill(failed_.begin(), failed_.end(), false);
    for (unsigned i = 0; i < chunks_.size(); ++i) if (chunks_[i]) remove(i);
    ++generation_;
    listed_.clear();
}

bool Resident::update(const Names& visible, const Names& ahead, const Retire& retire, std::string& why,
                      const Requests& requests) {
    enum Need : uint8_t { None, Guess, Arrival, Show };
    std::vector<Need> wanted(chunks_.size());
    std::vector<LevelStreamGate::Ticket> tickets;
    if (!requests.empty()) tickets.resize(chunks_.size());
    auto ticket = [&](unsigned i) { return tickets.empty() ? LevelStreamGate::Ticket{} : tickets[i]; };
    for (auto& key : ahead) {
        auto it = by_name_.find(key);
        if (it != by_name_.end()) wanted[it->second] = Guess;
    }
    for (const auto& request : requests) {
        auto it = by_name_.find(request.first);
        if (it == by_name_.end() || !chapter_ || !chapter_->entries().count(request.second) ||
            tickets[it->second]) {
            why = "invalid display request " + request.first;
            return false;
        }
        wanted[it->second] = Arrival;
        tickets[it->second] = request.second;
    }
    for (auto& key : visible) {
        auto it = by_name_.find(key);
        if (it == by_name_.end()) { why = "unknown display level " + key; return false; }
        const auto id = ticket(it->second);
        if (id && !chapter_->entries().at(id).published) {
            why = "unpublished display level " + key;
            return false;
        }
        wanted[it->second] = Show;
    }
    // Continue may cancel and request the same package again between two frames.
    auto stale = [&](unsigned i) {
        return chunks_[i] && chunks_[i]->game_owned && chunks_[i]->ticket != ticket(i);
    };
    bool moving = false, changing = false, demand = false, arrival = false;
    for (unsigned i = 0; i < wanted.size(); ++i) {
        const bool drawn = dir_.levels[i].vertices.bytes;
        const bool shown = chunks_[i] && chunks_[i]->visible;
        if ((wanted[i] == Show) != shown || (shown && stale(i))) {
            moving = true;
            changing |= drawn;
        }
        if (drawn && (!chunks_[i] || stale(i))) {
            demand |= wanted[i] == Show;
            arrival |= wanted[i] == Arrival;
        }
    }
    if (job_) {
        const unsigned level = job_->level;
        const auto need = wanted[level];
        const bool cancel = stale(level) || !need || (need == Guess && (demand || arrival) && !done());
        const bool required = job_->game_owned;
        if ((cancel || need == Show || demand || done()) && !join(cancel, why)) {
            if (required) return false;
            // A promoted guess gets one fresh required read.
            failed_[level] = need == Guess;
            if (log_) log_(("stream_prediction_failed " + why).c_str());
            why.clear();
        }
    }
    if (changing) {
        retire();
        visible_.clear();
        listed_.clear();
    }
    for (unsigned i = 0; i < wanted.size(); ++i) {
        if (wanted[i] != Guess) failed_[i] = false;
        if (!chunks_[i]) continue;
        if (!wanted[i] || stale(i)) { remove(i); continue; }
        auto& c = *chunks_[i];
        if (wanted[i] != Show) c.visible = false;
        // Adopt a finished prediction without reading it twice. Only the game
        // marks its half ready, publishes the ticket and eventually releases it.
        if (ticket(i) && !c.game_owned && c.complete) {
            if (c.published) local_.release(c.ticket);
            else local_.cancel(c.ticket);
            c.game_owned = true;
            c.ticket = ticket(i);
            c.published = false;
            chapter_->display_ready(c.ticket);
        }
    }
    auto required_read = [&](unsigned i) {
        if (start(i, why, ticket(i))) return true;
        // Only guesses may relinquish a slot. Hidden game residents still own theirs.
        bool released = false;
        for (unsigned j = 0; j < wanted.size(); ++j) {
            if (wanted[j] != Guess || !chunks_[j] || !share_memory(i, j)) continue;
            remove(j);
            released = true;
        }
        if (!released || !start(i, why, ticket(i))) {
            for (unsigned j = 0; j < wanted.size(); ++j)
                if (wanted[j] == Guess && chunks_[j]) remove(j);
            if (!start(i, why, ticket(i), true)) return false;
        }
        why.clear();
        return true;
    };
    if (moving) {
        for (unsigned i = 0; i < wanted.size(); ++i) {
            if (wanted[i] != Show || chunks_[i]) continue;
            if (!required_read(i)) return false;
            if (job_ && job_->level == i && !join(false, why)) return false;
        }
        for (unsigned i = 0; i < wanted.size(); ++i) {
            if (wanted[i] != Show) continue;
            auto& c = *chunks_[i];
            if (!c.published) {
                if (!c.game_owned) local_.game_ready(c.ticket);
                if (!c.complete || (!c.game_owned && !local_.publish(c.ticket))) {
                    why = std::string("incomplete display publication at ") + dir_.levels[i].name;
                    return false;
                }
                c.published = true;
            }
            c.visible = true;
            if (changing && dir_.levels[i].vertices.bytes) visible_.push_back(&c);
        }
        if (changing) {
            ++generation_;
            listed_.clear();
            if (reads_after_show) show_wait_ = kReadsAfterShow;
        }
    }
    if (!job_) {
        for (unsigned i = 0; i < wanted.size(); ++i) {
            if (wanted[i] != Arrival || chunks_[i]) continue;
            if (!required_read(i)) return false;
            if (job_) break;
        }
    }
    if (!job_ && !show_wait_) {
        for (unsigned i = 0; i < wanted.size(); ++i) {
            if (wanted[i] != Guess || chunks_[i] || failed_[i]) continue;
            std::string deferred;
            if (!start(i, deferred)) continue;
            if (job_) break;
        }
    }
    return true;
}

bool bind_slow = std::getenv("ME_BIND_SLOW") != nullptr;

LevelTables join_level(SceneData& scene, const SceneData& level, const std::function<int(int)>& image,
                       const LevelTexts* texts) {
    if (texts && texts->ends.empty()) texts = nullptr;
    size_t text = 0;
    LevelTables at;
    at.material = int(scene.materials.size());
    at.binding = int(scene.bindings.size());
    at.light = int(scene.lightmaps.size());
    scene.bindings.insert(scene.bindings.end(), level.bindings.begin(), level.bindings.end());
    for (auto m : level.materials) {
        if (texts) {
            texts->copy(text++, m.name);
            texts->copy(text++, m.runner_actor);
        }
        m.texture_index = image(m.texture_index);
        // A look names the slot of its material, which moves with the level.
        MeMaterialLook look;
        std::string path;
        size_t slot = 0;
        if (at.material && look.parse(m.name, &path, &slot))
            m.name = look.name(path, slot + size_t(at.material));
        scene.materials.push_back(std::move(m));
    }
    if (texts) for (size_t i = size_t(at.binding); i < scene.bindings.size(); ++i) {
        auto& b = scene.bindings[i];
        for (auto* value : {&b.actor, &b.component, &b.level}) texts->copy(text++, *value);
    }
    if (!bind_slow) {
        for (const auto& lm : level.lightmaps)
            scene.lightmaps.emplace_back().texture_index = image(lm.texture_index);
        return at;
    }
    for (auto lm : level.lightmaps) {
        lm.texture_index = image(lm.texture_index);
        scene.lightmaps.push_back(std::move(lm));
    }
    return at;
}

void Resident::assemble(SceneData& scene, std::vector<unsigned>& textures) {
    scene = {};
    textures.clear();
    listed_.clear();
    if (!bind_slow) {
        size_t materials = 0, bindings = 0, lights = 0;
        for (const auto* chunk : visible_) {
            materials += chunk->scene.materials.size();
            bindings += chunk->scene.bindings.size();
            lights += chunk->scene.lightmaps.size();
        }
        scene.materials.reserve(materials);
        scene.bindings.reserve(bindings);
        scene.lightmaps.reserve(lights);
        place_.resize(dir_.images.size(), -1);
        for (auto* chunk : visible_) {
            const auto first = dir_.levels[chunk->level].first;
            static_cast<LevelTables&>(*chunk) = join_level(scene, chunk->scene, [&](int local) {
                if (local < 0) return -1;
                const unsigned global = dir_.refs[first + local];
                if (place_[global] < 0) {
                    place_[global] = int(textures.size());
                    textures.push_back(global);
                }
                return place_[global];
            }, &chunk->texts);
        }
        for (const unsigned global : textures) place_[global] = -1;
        return;
    }
    std::map<unsigned, int> slots;
    for (auto* chunk : visible_) {
        auto& l = dir_.levels[chunk->level];
        auto remap = [&](int local) {
            if (local < 0) return -1;
            unsigned global = dir_.refs[l.first + local];
            auto entry = slots.emplace(global, int(textures.size()));
            if (entry.second) {
                textures.push_back(global);
                scene.textures.push_back(std::to_string(global));
            }
            return entry.first->second;
        };
        static_cast<LevelTables&>(*chunk) = join_level(scene, chunk->scene, remap, &chunk->texts);
    }
}

bool Resident::upload_changes(std::vector<SceneDraw>& draws, std::vector<float>& centers) {
    bool same = !visible_.empty() && listed_.size() == visible_.size();
    if (!same) {
        listed_.assign(visible_.size(), {SIZE_MAX, 0});
        draws.clear();
    }
    const size_t old = draws.size();
    size_t budget = SceneLodStream::kFrameBytes, at = 0;
    for (size_t n = 0; n < visible_.size(); ++n) {
        auto& c = *visible_[n];
        const auto update = c.stream.upload(budget);
        budget -= std::min(budget, update.bytes);
        const auto& from = c.stream.draws();
        auto& part = listed_[n];
        if (update.groups || part.first != at || part.count != from.size()) {
            const size_t end = at + from.size();
            if (draws.size() < end) draws.resize(end);
            centers.resize(draws.size() * 3);
            for (size_t i = 0; i < from.size(); ++i) {
                auto d = from[i];
                d.first_vertex += c.vertices.start / sizeof(SceneVertex);
                d.first_index += c.indices.start / sizeof(uint16_t);
                c.move(d);
                same = same && at + i < old && shows_the_same(d, draws[at + i]);
                draws[at + i] = d;
            }
            std::copy(c.stream.centers().begin(), c.stream.centers().end(), centers.begin() + at * 3);
            part = {at, from.size()};
        }
        at += from.size();
    }
    same = same && at == old;
    draws.resize(at);
    centers.resize(at * 3);
    return same;
}

void Resident::select(const Camera& camera, float pixels, float aspect, float bias) {
    for (auto* chunk : visible_) chunk->stream.select(camera, pixels, aspect, bias);
}

void Resident::upload(std::vector<SceneDraw>& draws, std::vector<float>& centers) {
    draws.clear();
    centers.clear();
    size_t budget = SceneLodStream::kFrameBytes;
    for (auto* c : visible_) {
        auto& stream = c->stream;
        budget -= std::min(budget, stream.upload(budget).bytes);
        for (auto d : stream.draws()) {
            d.first_vertex += c->vertices.start / sizeof(SceneVertex);
            d.first_index += c->indices.start / sizeof(uint16_t);
            c->move(d);
            draws.push_back(d);
        }
        centers.insert(centers.end(), stream.centers().begin(), stream.centers().end());
    }
}

} // namespace amr::vita::levels
