#pragma once
// reforce extension (docs/terrain-design.md): streams a terrain World's chunks around a moving point. Worker threads
// build each chunk's mesh (engine::terrain::World::buildChunk) and hand it to an upload hook (the GPU side makes its
// buffer there, off the render thread); the owner calls update() once a frame on its own thread: finished chunks are
// adopted, chunks that came into reach are requested nearest first, chunks out of reach are dropped (their uploads
// released on the owner's thread). Nothing allocates on the owner's thread after construction: a direct-mapped table
// of kTable x kTable chunks (toroidal: a chunk's cell is its key mod kTable) and fixed rings for the requests and the
// results.
//
// Holes: a chunk is drawn only once built, so the reach (genRadius) runs well ahead of what is drawn; ready(x, z, r)
// says whether every chunk within r is in, and wait() blocks until it is (tests, the first frame of offline renders).

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

#include "engine/Terrain.hpp"

namespace reforce::engine::terrain {

class Streamer {
public:
    // Called on a worker with the finished mesh; returns the uploaded chunk (null: keep the mesh's counts only, e.g.
    // in tests). Must be thread-safe.
    using Upload = std::function<std::shared_ptr<void>(const ChunkMesh&)>;
    static constexpr int kTable = 64;  // reach up to ~31 chunks (7.9 km) each way

    struct Chunk {
        ChunkKey key;
        enum class State : std::uint8_t { Empty, Queued, Ready } state = State::Empty;
        std::shared_ptr<void> gpu;
        std::uint32_t groundVertices = 0, waterVertices = 0, trees = 0;
        float yMin = 0, yMax = 0;
        std::uint64_t checksum = 0;  // of the mesh's bytes (tests: determinism, seams)
        // The owner's bookkeeping (render/TerrainPipeline): when it first came within the draw radius, in the
        // flight's seconds (< 0: not yet), for its fade-in. Reset with the rest when the cell is reused.
        mutable double shownAt = -1;
    };

    Streamer(std::shared_ptr<const World> world, Upload upload, int threads = 2, double genRadius = 2600.0);
    ~Streamer();
    Streamer(const Streamer&) = delete;
    Streamer& operator=(const Streamer&) = delete;

    const World& world() const { return *world_; }
    std::shared_ptr<const World> worldPtr() const { return world_; }
    double genRadius() const { return genRadius_; }

    // The owner's thread, once a frame: adopt, request, drop.
    void update(double x, double z);
    // Every chunk within `radius` of (x, z) built (call after update)?
    bool ready(double x, double z, double radius) const;
    // Blocks (updating) until ready(x, z, radius) or `seconds` pass; true when ready.
    bool wait(double x, double z, double radius, double seconds = 30.0);
    // Ready chunks within `radius` (nearest first). `out` is cleared; reserve it to avoid allocations.
    void collect(double x, double z, double radius, std::vector<const Chunk*>& out) const;
    const Chunk* find(ChunkKey k) const;

    int queued() const;          // requested, not yet built
    std::uint64_t built() const { return built_.load(); }

private:
    struct Result {
        ChunkKey key;
        std::shared_ptr<void> gpu;
        std::uint32_t groundVertices = 0, waterVertices = 0, trees = 0;
        float yMin = 0, yMax = 0;
        std::uint64_t checksum = 0;
    };
    static int cell(ChunkKey k);
    void work();

    std::shared_ptr<const World> world_;
    Upload upload_;
    double genRadius_;
    std::vector<Chunk> table_;
    std::vector<ChunkKey> wanted_;  // scratch (update)

    mutable std::mutex mu_;
    std::condition_variable cv_;
    std::vector<ChunkKey> requests_;  // ring
    std::size_t reqHead_ = 0, reqCount_ = 0;
    std::vector<Result> results_;     // ring
    std::size_t resHead_ = 0, resCount_ = 0;
    std::vector<Result> adopt_;       // scratch (update)
    bool stop_ = false;
    std::atomic<std::uint64_t> built_{0};
    std::vector<std::thread> threads_;
};

}  // namespace reforce::engine::terrain
