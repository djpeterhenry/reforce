// reforce extension: streams a terrain World's chunks (see TerrainStream.hpp).
#include "engine/TerrainStream.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>

namespace reforce::engine::terrain {
namespace {

constexpr std::size_t kRing = std::size_t(Streamer::kTable) * Streamer::kTable;

std::uint64_t checksumOf(const ChunkMesh& m) {
    std::uint64_t h = 1469598103934665603ull;
    auto bytes = [&](const void* p, std::size_t n) {
        const auto* b = static_cast<const unsigned char*>(p);
        for (std::size_t i = 0; i < n; ++i) h = (h ^ b[i]) * 1099511628211ull;
    };
    bytes(m.vertices.data(), m.vertices.size() * sizeof(Vertex));
    bytes(m.trees.data(), m.trees.size() * sizeof(Tree));
    return h;
}

}  // namespace

Streamer::Streamer(std::shared_ptr<const World> world, Upload upload, int threads, double genRadius)
    : world_(std::move(world)), upload_(std::move(upload)),
      genRadius_(std::clamp(std::isfinite(genRadius) ? genRadius : 2600.0, kChunk, (kTable / 2 - 2) * kChunk)) {
    table_.resize(kRing);
    wanted_.reserve(kRing);
    requests_.resize(kRing);
    results_.resize(kRing);
    adopt_.reserve(kRing);
    threads = std::clamp(threads, 1, 8);
    for (int i = 0; i < threads; ++i) threads_.emplace_back([this] { work(); });
}

Streamer::~Streamer() {
    {
        std::lock_guard<std::mutex> lk(mu_);
        stop_ = true;
    }
    cv_.notify_all();
    for (auto& t : threads_) t.join();
}

int Streamer::cell(ChunkKey k) {
    const int x = ((k.x % kTable) + kTable) % kTable, z = ((k.z % kTable) + kTable) % kTable;
    return z * kTable + x;
}

void Streamer::work() {
    ChunkMesh mesh;
    for (;;) {
        ChunkKey key;
        {
            std::unique_lock<std::mutex> lk(mu_);
            cv_.wait(lk, [&] { return stop_ || reqCount_ > 0; });
            if (stop_) return;
            key = requests_[reqHead_];
            reqHead_ = (reqHead_ + 1) % kRing;
            --reqCount_;
        }
        world_->buildChunk(key, mesh);
        Result r;
        r.key = key;
        r.groundVertices = mesh.groundVertices;
        r.waterVertices = mesh.waterVertices;
        r.trees = std::uint32_t(mesh.trees.size());
        r.yMin = mesh.yMin;
        r.yMax = mesh.yMax;
        r.checksum = checksumOf(mesh);
        if (upload_) r.gpu = upload_(mesh);
        {
            std::lock_guard<std::mutex> lk(mu_);
            if (resCount_ < kRing) {
                results_[(resHead_ + resCount_) % kRing] = std::move(r);
                ++resCount_;
            }
        }
        built_.fetch_add(1);
    }
}

void Streamer::update(double x, double z) {
    if (!std::isfinite(x) || !std::isfinite(z)) return;
    // Adopt what the workers finished (the uploads move out under the lock; dropped ones are released here).
    adopt_.clear();
    {
        std::lock_guard<std::mutex> lk(mu_);
        while (resCount_ > 0) {
            adopt_.push_back(std::move(results_[resHead_]));
            results_[resHead_] = Result{};
            resHead_ = (resHead_ + 1) % kRing;
            --resCount_;
        }
    }
    for (Result& r : adopt_) {
        Chunk& c = table_[std::size_t(cell(r.key))];
        if (c.key != r.key || c.state != Chunk::State::Queued) continue;  // dropped meanwhile
        c.state = Chunk::State::Ready;
        c.gpu = std::move(r.gpu);
        c.groundVertices = r.groundVertices;
        c.waterVertices = r.waterVertices;
        c.trees = r.trees;
        c.yMin = r.yMin;
        c.yMax = r.yMax;
        c.checksum = r.checksum;
    }
    adopt_.clear();
    // Drop what is out of reach (a little hysteresis), request what came into it.
    const ChunkKey me = chunkOf(x, z);
    const double drop = genRadius_ + 1.5 * kChunk;
    for (Chunk& c : table_) {
        if (c.state == Chunk::State::Empty) continue;
        const double x0 = double(c.key.x) * kChunk, z0 = double(c.key.z) * kChunk;
        const double nx = std::clamp(x, x0, x0 + kChunk) - x, nz = std::clamp(z, z0, z0 + kChunk) - z;
        const bool far = nx * nx + nz * nz > drop * drop || std::abs(c.key.x - me.x) >= kTable / 2 ||
                         std::abs(c.key.z - me.z) >= kTable / 2;
        if (far) c = Chunk{};
    }
    chunksAround(x, z, genRadius_, wanted_);
    bool any = false;
    {
        std::lock_guard<std::mutex> lk(mu_);
        for (const ChunkKey& k : wanted_) {
            Chunk& c = table_[std::size_t(cell(k))];
            if (c.state != Chunk::State::Empty && c.key == k) continue;
            if (reqCount_ >= kRing) break;
            c = Chunk{};
            c.key = k;
            c.state = Chunk::State::Queued;
            requests_[(reqHead_ + reqCount_) % kRing] = k;
            ++reqCount_;
            any = true;
        }
    }
    if (any) cv_.notify_all();
}

const Streamer::Chunk* Streamer::find(ChunkKey k) const {
    const Chunk& c = table_[std::size_t(cell(k))];
    return c.key == k && c.state != Chunk::State::Empty ? &c : nullptr;
}

bool Streamer::ready(double x, double z, double radius) const {
    const ChunkKey me = chunkOf(x, z);
    const int r = int(std::ceil(radius / kChunk)) + 1;
    for (int dz = -r; dz <= r; ++dz)
        for (int dx = -r; dx <= r; ++dx) {
            const ChunkKey k{me.x + dx, me.z + dz};
            const double x0 = double(k.x) * kChunk, z0 = double(k.z) * kChunk;
            const double nx = std::clamp(x, x0, x0 + kChunk) - x, nz = std::clamp(z, z0, z0 + kChunk) - z;
            if (nx * nx + nz * nz > radius * radius) continue;
            const Chunk* c = find(k);
            if (!c || c->state != Chunk::State::Ready) return false;
        }
    return true;
}

bool Streamer::wait(double x, double z, double radius, double seconds) {
    const auto until = std::chrono::steady_clock::now() + std::chrono::duration<double>(std::max(0.0, seconds));
    for (;;) {
        update(x, z);
        if (ready(x, z, radius)) return true;
        if (std::chrono::steady_clock::now() > until) return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
}

void Streamer::collect(double x, double z, double radius, std::vector<const Chunk*>& out) const {
    out.clear();
    const ChunkKey me = chunkOf(x, z);
    const int r = int(std::ceil(radius / kChunk)) + 1;
    // Rings outwards (near first, roughly: good enough for early depth rejection).
    for (int ring = 0; ring <= r; ++ring)
        for (int dz = -ring; dz <= ring; ++dz)
            for (int dx = -ring; dx <= ring; ++dx) {
                if (std::max(std::abs(dx), std::abs(dz)) != ring) continue;
                const ChunkKey k{me.x + dx, me.z + dz};
                const double x0 = double(k.x) * kChunk, z0 = double(k.z) * kChunk;
                const double nx = std::clamp(x, x0, x0 + kChunk) - x, nz = std::clamp(z, z0, z0 + kChunk) - z;
                if (nx * nx + nz * nz > radius * radius) continue;
                const Chunk* c = find(k);
                if (c && c->state == Chunk::State::Ready) out.push_back(c);
            }
}

int Streamer::queued() const {
    int n = 0;
    for (const Chunk& c : table_) n += c.state == Chunk::State::Queued;
    return n;
}

}  // namespace reforce::engine::terrain
