#pragma once
// MilkDrop's expression language (EEL2 as MilkDrop 2 uses it; docs/milkdrop-design.md, route B).
//
// Code is compiled once into a tree of nodes that point straight at their variables' storage, then run per frame /
// per vertex / per point. Semantics follow MilkDrop and projectM's projectm-eval (its docs/Expression-Syntax.md is the
// reference used here):
//   - one number type (double); names are case-insensitive; an unknown name is a variable (0 until written);
//   - statements are separated by ';', a list's value is its last statement's;
//   - operators, lowest first: = then += -= *= /= %= ^= &= |= (right), ?: (right), ||, &&, |, &, == !=, < > <= >=,
//     + -, * /, %, !, ^ (pow, left), unary - +, [] (megabuf: `i[]`, `i[j]`, `gmem[i]`);
//   - `==`, `!=`, the boolean operators and `while` compare with a 0.00001 tolerance; `if` and `?:` test exactly != 0;
//   - x/0 = 0, `%` and `&`/`|` work on integers (x%0 = 0), pow of 0 to a negative power = 0 (and NaN results = 0),
//     sqrt(x) = sqrt(|x|), int() = floor();
//   - those are projectm-eval's (Globals::projectM). MilkDrop's (the default) are ns-eel2's on the x87 as MilkDrop sets
//     the FPU up (single precision; ns-eel2 truncates while preset code runs): + - * / give single-precision results
//     truncated toward zero, x/0 = +-inf and 0/0 = NaN, pow is the C library's, `%` works on the magnitudes as 32-bit
//     integers (-7 % 3 = 1), and a megabuf index is truncated after adding 0.00001;
//   - assignments return a reference: `if(c, a, b) = 1` and `assign(if(c, a, b), 1)` write a or b;
//   - loop(n, code) runs code n times, while(code) until it returns 0, both capped at 1 << 20 iterations;
//   - megabuf (one per context) and gmegabuf (shared) hold 8388608 doubles each, allocated in 65536-entry blocks;
//     reg00..reg99 are shared too.
// Global state (gmegabuf, regNN) lives in a Globals that the caller owns and shares between the contexts of a preset.

#include <array>
#include <random>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace reforce::milk::eel {

// A megabuf: 128 blocks of 65536 doubles, each allocated on first write.
class Memory {
public:
    static constexpr std::int64_t kBlock = 65536;
    static constexpr std::int64_t kBlocks = 128;
    static constexpr std::int64_t kSize = kBlock * kBlocks;

    // The slot for index i (floor(i + 0.0001); MilkDrop: truncated after adding 0.00001); nullptr outside
    // 0 .. kSize-1. A read of a block that was never written returns a shared zero (written through `slot`, it
    // allocates the block).
    double* slot(double index);
    double read(double index) const;
    void clear();
    // Where the arithmetic choice lives (Globals::projectM); unset = projectM's.
    void setProjectM(const bool* projectM) { projectM_ = projectM; }

private:
    std::int64_t index(double i) const;
    std::array<std::unique_ptr<double[]>, kBlocks> blocks_{};
    const bool* projectM_ = nullptr;
};

// rand(): MilkDrop's own generator (ns-eel2's genrand_int32: the Mersenne Twister MT19937), one stream for all of a
// preset's code, as in MilkDrop where every block calls the same one. MilkDrop seeds it once with 0x4141f00d
// (kMilkDropRandSeed) and never again; projectM does the same, so a preset run from its start with that seed draws
// the same numbers in both.
inline constexpr std::uint32_t kMilkDropRandSeed = 0x4141f00du;
struct Rng {
    std::mt19937 mt{kMilkDropRandSeed};
    std::uint32_t next() { return std::uint32_t(mt()); }
    void seed(std::uint32_t s) { mt.seed(s); }
};

struct Globals {
    Globals() { gmem.setProjectM(&projectM); }
    Globals(const Globals&) = delete;
    Globals& operator=(const Globals&) = delete;
    Memory gmem;
    std::array<double, 100> reg{};
    Rng rng;  // rand(), shared by every context of a preset
    // The arithmetic: projectm-eval's when set, MilkDrop's (ns-eel2 on the x87) when not. Read as code runs.
    bool projectM = false;
};

class Node;

// Variables (by lower-case name) and the local megabuf of one execution context.
class Context {
public:
    explicit Context(Globals* globals);
    ~Context();
    Context(const Context&) = delete;
    Context& operator=(const Context&) = delete;

    // The storage of a variable, created (0) on first use; stable for the context's lifetime.
    double* var(std::string_view name);
    // The variable's storage if it exists.
    double* find(std::string_view name) const;
    // Every user-visible variable (lower-case name -> storage), e.g. to copy values between contexts.
    const std::unordered_map<std::string, double*>& vars() const { return byName_; }

    Memory& mem() { return mem_; }
    Globals& globals() { return *globals_; }
    Rng& rng() { return globals_->rng; }

private:
    Globals* globals_;
    Memory mem_;
    std::unordered_map<std::string, double*> byName_;
    std::vector<std::unique_ptr<double[]>> chunks_;  // variable storage, 64 per chunk
    int used_ = 64;
};

// One compiled code block. Empty code compiles to a program that does nothing.
class Program {
public:
    Program();
    ~Program();
    Program(Program&&) noexcept;
    Program& operator=(Program&&) noexcept;

    // Compiles `code` against `ctx` (whose variables it binds). On a syntax error the program is empty, ok() is
    // false and error() says where.
    static Program compile(Context& ctx, std::string_view code);

    // Runs the program and returns the value of its last statement (0 if empty).
    double run() const;

    bool ok() const { return error_.empty(); }
    bool empty() const { return root_ == nullptr; }
    const std::string& error() const { return error_; }

private:
    std::unique_ptr<Node> root_;
    std::string error_;
};

}  // namespace reforce::milk::eel
