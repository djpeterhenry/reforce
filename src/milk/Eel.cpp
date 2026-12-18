// MilkDrop expression language: lexer, Pratt parser and the node tree it runs (see Eel.hpp for the semantics).
#include "milk/Eel.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <limits>

namespace reforce::milk::eel {

namespace {

constexpr double kClose = 0.00001;           // MilkDrop's compare tolerance (g_closefact)
constexpr std::int64_t kMaxLoop = 1 << 20;   // loop()/while() cap


std::string lower(std::string_view s) {
    std::string out(s);
    for (char& c : out) c = char(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

std::int64_t memIndex(double index) { return std::int64_t(std::floor(index + 0.0001)); }

// ns-eel2 on the x87 as MilkDrop runs it: MilkDrop sets the FPU to single precision and ns-eel2 to truncation while
// preset code runs, so each + - * / result keeps 24 significant bits, truncated toward zero.
double chop24(double r) {
    std::uint64_t b;
    std::memcpy(&b, &r, sizeof b);
    const std::uint64_t exp = (b >> 52) & 0x7FF;
    if (exp == 0 || exp == 0x7FF) return r;  // zero, denormal (far below anything a preset uses), inf, NaN
    b &= ~((std::uint64_t(1) << 29) - 1);
    std::memcpy(&r, &b, sizeof r);
    return r;
}

// fistp: truncated (ns-eel2's rounding mode) to a 32 / 64-bit integer; out of range or NaN gives the "integer
// indefinite" 0x80000000 / 0x8000000000000000.
std::int32_t fistp32(double x) {
    if (!(x > -2147483649.0 && x < 2147483648.0)) return std::numeric_limits<std::int32_t>::min();
    return std::int32_t(x);
}
std::int64_t fistp64(double x) {
    if (!(x > -9223372036854775808.0 && x < 9223372036854775808.0)) return std::numeric_limits<std::int64_t>::min();
    return std::int64_t(x);
}

}  // namespace

// --- Memory ---------------------------------------------------------------------------------------------------------

std::int64_t Memory::index(double i) const {
    if (projectM_ && !*projectM_) return fistp32(chop24(i + 0.00001));  // MilkDrop
    return memIndex(i);
}

double* Memory::slot(double index) {
    if (!(index > -1.0)) return nullptr;  // also NaN
    const std::int64_t i = this->index(index);
    if (i < 0 || i >= kSize) return nullptr;
    auto& block = blocks_[std::size_t(i / kBlock)];
    if (!block) {
        block = std::make_unique<double[]>(std::size_t(kBlock));
        std::fill_n(block.get(), kBlock, 0.0);
    }
    return &block[std::size_t(i % kBlock)];
}

double Memory::read(double index) const {
    if (!(index > -1.0)) return 0.0;
    const std::int64_t i = this->index(index);
    if (i < 0 || i >= kSize) return 0.0;
    const auto& block = blocks_[std::size_t(i / kBlock)];
    return block ? block[std::size_t(i % kBlock)] : 0.0;
}

void Memory::clear() {
    for (auto& b : blocks_) b.reset();
}


// --- Context --------------------------------------------------------------------------------------------------------

Context::Context(Globals* globals) : globals_(globals) { mem_.setProjectM(&globals->projectM); }
Context::~Context() = default;

double* Context::find(std::string_view name) const {
    const auto it = byName_.find(lower(name));
    return it == byName_.end() ? nullptr : it->second;
}

double* Context::var(std::string_view name) {
    std::string key = lower(name);
    if (auto it = byName_.find(key); it != byName_.end()) return it->second;
    // reg00 .. reg99 (exactly two digits) are shared between all contexts.
    if (key.size() == 5 && key.compare(0, 3, "reg") == 0 && std::isdigit(static_cast<unsigned char>(key[3])) &&
        std::isdigit(static_cast<unsigned char>(key[4]))) {
        double* p = &globals_->reg[std::size_t((key[3] - '0') * 10 + (key[4] - '0'))];
        byName_.emplace(std::move(key), p);
        return p;
    }
    if (used_ == 64) {
        chunks_.push_back(std::make_unique<double[]>(64));
        std::fill_n(chunks_.back().get(), 64, 0.0);
        used_ = 0;
    }
    double* p = &chunks_.back()[std::size_t(used_++)];
    byName_.emplace(std::move(key), p);
    return p;
}

// --- Nodes ----------------------------------------------------------------------------------------------------------

class Node {
public:
    virtual ~Node() = default;
    virtual double eval() = 0;
    // The storage this node refers to (a variable or a megabuf slot), or `tmp` holding its value.
    virtual double* ref(double& tmp) {
        tmp = eval();
        return &tmp;
    }
};

using NodeP = std::unique_ptr<Node>;

namespace {

struct Const final : Node {
    double v;
    explicit Const(double v) : v(v) {}
    double eval() override { return v; }
};

struct Var final : Node {
    double* p;
    explicit Var(double* p) : p(p) {}
    double eval() override { return *p; }
    double* ref(double&) override { return p; }
};

struct Mem final : Node {
    NodeP index;
    Memory* mem;
    Mem(NodeP i, Memory* m) : index(std::move(i)), mem(m) {}
    double eval() override { return mem->read(index->eval()); }
    double* ref(double& tmp) override {
        double* p = mem->slot(index->eval());
        if (p) return p;
        tmp = 0.0;
        return &tmp;
    }
};

struct Seq final : Node {
    std::vector<NodeP> items;
    double eval() override {
        double v = 0.0;
        for (auto& n : items) v = n->eval();
        return v;
    }
    double* ref(double& tmp) override {
        for (std::size_t i = 0; i + 1 < items.size(); ++i) items[i]->eval();
        return items.back()->ref(tmp);
    }
};

struct Assign final : Node {
    NodeP lhs, rhs;
    Assign(NodeP l, NodeP r) : lhs(std::move(l)), rhs(std::move(r)) {}
    double* ref(double& tmp) override {
        double* p = lhs->ref(tmp);
        const double v = rhs->eval();
        *p = v;
        return p;
    }
    double eval() override {
        double tmp;
        return *ref(tmp);
    }
};

using Fn2 = double (*)(double, double);
using Fn1 = double (*)(double);

Fn2 milkDropVariant(Fn2 f);
Fn1 milkDropVariant(Fn1 f);

// A binary operator with projectm-eval's semantics (fn) and, where they differ, MilkDrop's (md), picked as it runs.
struct Op2 {
    Fn2 fn, md;
    const bool* projectM;
    Op2(Fn2 f, const bool* pm) : fn(f), md(milkDropVariant(f)), projectM(pm) {}
    double operator()(double a, double b) const { return md && !*projectM ? md(a, b) : fn(a, b); }
};

struct OpAssign final : Node {
    NodeP lhs, rhs;
    Op2 fn;
    OpAssign(NodeP l, NodeP r, Op2 f) : lhs(std::move(l)), rhs(std::move(r)), fn(f) {}
    double* ref(double& tmp) override {
        double* p = lhs->ref(tmp);
        const double v = rhs->eval();
        *p = fn(*p, v);
        return p;
    }
    double eval() override {
        double tmp;
        return *ref(tmp);
    }
};

struct Bin final : Node {
    NodeP a, b;
    Op2 fn;
    Bin(NodeP a, NodeP b, Op2 f) : a(std::move(a)), b(std::move(b)), fn(f) {}
    double eval() override {
        const double x = a->eval();
        return fn(x, b->eval());
    }
};

// A unary function the same way as Op2.
struct Op1 {
    Fn1 fn, md;
    const bool* projectM;
    Op1(Fn1 f, const bool* pm) : fn(f), md(milkDropVariant(f)), projectM(pm) {}
    double operator()(double a) const { return md && !*projectM ? md(a) : fn(a); }
};

struct Un final : Node {
    NodeP a;
    Op1 fn;
    Un(NodeP a, Op1 f) : a(std::move(a)), fn(f) {}
    double eval() override { return fn(a->eval()); }
};

// if() and ?: take the first branch when the condition is nonzero in projectm-eval, and when it is at least
// g_closefact from zero in MilkDrop (so NaN takes the second).
struct If final : Node {
    NodeP c, t, f;
    const bool* projectM;
    If(NodeP c, NodeP t, NodeP f, const bool* pm) : c(std::move(c)), t(std::move(t)), f(std::move(f)), projectM(pm) {}
    bool cond() {
        const double v = c->eval();
        return *projectM ? v != 0.0 : std::fabs(v) >= kClose;
    }
    double eval() override { return cond() ? t->eval() : f->eval(); }
    double* ref(double& tmp) override { return cond() ? t->ref(tmp) : f->ref(tmp); }
};

struct AndOp final : Node {  // && (short-circuit)
    NodeP a, b;
    AndOp(NodeP a, NodeP b) : a(std::move(a)), b(std::move(b)) {}
    double eval() override {
        if (!(std::fabs(a->eval()) > kClose)) return 0.0;
        return std::fabs(b->eval()) > kClose ? 1.0 : 0.0;
    }
};

struct OrOp final : Node {  // || (short-circuit)
    NodeP a, b;
    OrOp(NodeP a, NodeP b) : a(std::move(a)), b(std::move(b)) {}
    double eval() override {
        if (std::fabs(a->eval()) > kClose) return 1.0;
        return std::fabs(b->eval()) > kClose ? 1.0 : 0.0;
    }
};

struct Loop final : Node {
    NodeP count, body;
    Loop(NodeP c, NodeP b) : count(std::move(c)), body(std::move(b)) {}
    double eval() override {
        const double c = count->eval();
        std::int64_t n = std::isfinite(c) ? std::int64_t(std::clamp(c, -1.0, double(kMaxLoop))) : 0;
        double v = 0.0;
        for (std::int64_t i = 0; i < n; ++i) v = body->eval();
        return v;
    }
};

struct While final : Node {
    NodeP body;
    explicit While(NodeP b) : body(std::move(b)) {}
    double eval() override {
        std::int64_t n = kMaxLoop;
        double v;
        do {
            v = body->eval();
        } while (std::fabs(v) > kClose && --n);
        return v;
    }
};

struct Rand final : Node {
    NodeP a;
    Rng* rng;
    Rand(NodeP a, Rng* r) : a(std::move(a)), rng(r) {}
    double eval() override {
        double m = std::floor(a->eval());
        if (!(m >= 1.0)) m = 1.0;
        return double(rng->next()) * (1.0 / double(0xFFFFFFFFu)) * m;
    }
};

struct MemCpy final : Node {
    NodeP dst, src, cnt;
    Memory* mem;
    MemCpy(NodeP d, NodeP s, NodeP c, Memory* m) : dst(std::move(d)), src(std::move(s)), cnt(std::move(c)), mem(m) {}
    double eval() override {
        const double d = dst->eval(), s = src->eval(), c = cnt->eval();
        std::int64_t di = memIndex(d), si = memIndex(s), n = std::isfinite(c) ? std::int64_t(c) : 0;
        if (n <= 0) return d;
        // Trim to the part that fits both ranges.
        if (di < 0) { n += di; si -= di; di = 0; }
        if (si < 0) { n += si; di -= si; si = 0; }
        n = std::min({n, Memory::kSize - di, Memory::kSize - si});
        if (n <= 0) return d;
        std::vector<double> tmp(static_cast<std::size_t>(n));
        for (std::int64_t i = 0; i < n; ++i) tmp[std::size_t(i)] = mem->read(double(si + i));
        for (std::int64_t i = 0; i < n; ++i) *mem->slot(double(di + i)) = tmp[std::size_t(i)];
        return d;
    }
};

struct MemSet final : Node {
    NodeP dst, val, cnt;
    Memory* mem;
    MemSet(NodeP d, NodeP v, NodeP c, Memory* m) : dst(std::move(d)), val(std::move(v)), cnt(std::move(c)), mem(m) {}
    double eval() override {
        const double d = dst->eval(), v = val->eval(), c = cnt->eval();
        std::int64_t di = memIndex(d), n = std::isfinite(c) ? std::int64_t(c) : 0;
        if (di < 0) { n += di; di = 0; }
        n = std::min(n, Memory::kSize - di);
        for (std::int64_t i = 0; i < n; ++i) *mem->slot(double(di + i)) = v;
        return d;
    }
};

// --- operator and function implementations ---

double fAdd(double a, double b) { return a + b; }
double fSub(double a, double b) { return a - b; }
double fMul(double a, double b) { return a * b; }
double fDiv(double a, double b) { return std::fabs(b) < kClose ? 0.0 : a / b; }
double fMod(double a, double b) {
    const auto d = std::int64_t(b);
    if (d == 0 || !std::isfinite(a)) return 0.0;
    return double(std::int64_t(a) % d);
}
double fPow(double a, double b) {
    if (std::fabs(a) < kClose && b < 0) return 0.0;
    const double r = std::pow(a, b);
    return std::isnan(r) ? 0.0 : r;
}
double fBitOr(double a, double b) { return double(std::int64_t(a) | std::int64_t(b)); }
double fBitAnd(double a, double b) { return double(std::int64_t(a) & std::int64_t(b)); }
double fEq(double a, double b) { return std::fabs(a - b) < kClose ? 1.0 : 0.0; }
double fNe(double a, double b) { return std::fabs(a - b) > kClose ? 1.0 : 0.0; }
double fLt(double a, double b) { return a < b ? 1.0 : 0.0; }
double fGt(double a, double b) { return a > b ? 1.0 : 0.0; }
double fLe(double a, double b) { return a <= b ? 1.0 : 0.0; }
double fGe(double a, double b) { return a >= b ? 1.0 : 0.0; }
double fBand(double a, double b) { return std::fabs(a) > kClose && std::fabs(b) > kClose ? 1.0 : 0.0; }
double fBor(double a, double b) { return std::fabs(a) > kClose || std::fabs(b) > kClose ? 1.0 : 0.0; }
double fMin(double a, double b) { return a < b ? a : b; }
double fMax(double a, double b) { return a > b ? a : b; }
double fAtan2(double a, double b) { return std::atan2(a, b); }
double fSigmoid(double a, double b) {
    const double t = 1.0 + std::exp(-a * b);
    return std::fabs(t) > kClose ? 1.0 / t : 0.0;
}

// MilkDrop's (ns-eel2 x86 under MilkDrop's FPU settings; see chop24).
double mdAdd(double a, double b) { return chop24(a + b); }
double mdSub(double a, double b) { return chop24(a - b); }
double mdMul(double a, double b) { return chop24(a * b); }
double mdDiv(double a, double b) { return chop24(a / b); }
double mdMod(double a, double b) {  // fabs, fistp dword, unsigned div; a zero divisor gives 0
    const auto d = std::uint32_t(fistp32(std::fabs(b)));
    if (d == 0) return 0.0;
    return double(std::int32_t(std::uint32_t(fistp32(std::fabs(a))) % d));
}
double mdPow(double a, double b) { return std::pow(a, b); }
double mdBitOr(double a, double b) { return double(fistp64(a) | fistp64(b)); }
double mdBitAnd(double a, double b) { return double(fistp64(a) & fistp64(b)); }

// x87 comparisons set C0 for "below" and for unordered (NaN), and ns-eel2 tests C0 alone, so NaN makes above(),
// below(), equal() and bnot() true, and min(NaN, x) NaN.
double mdLt(double a, double b) { return !(a >= b) ? 1.0 : 0.0; }
double mdGt(double a, double b) { return !(a <= b) ? 1.0 : 0.0; }
double mdEq(double a, double b) { return !(std::fabs(a - b) >= kClose) ? 1.0 : 0.0; }
double mdNe(double a, double b) { return std::fabs(a - b) >= kClose ? 1.0 : 0.0; }
double mdMin(double a, double b) { return !(a >= b) ? a : b; }

Fn2 milkDropVariant(Fn2 f) {
    if (f == fLt) return mdLt;
    if (f == fGt) return mdGt;
    if (f == fEq) return mdEq;
    if (f == fNe) return mdNe;
    if (f == fMin) return mdMin;
    if (f == fAdd) return mdAdd;
    if (f == fSub) return mdSub;
    if (f == fMul) return mdMul;
    if (f == fDiv) return mdDiv;
    if (f == fMod) return mdMod;
    if (f == fPow) return mdPow;
    if (f == fBitOr) return mdBitOr;
    if (f == fBitAnd) return mdBitAnd;
    return nullptr;
}

double fNeg(double a) { return -a; }
double fNot(double a) { return std::fabs(a) < kClose ? 1.0 : 0.0; }
double mdNot(double a) { return !(std::fabs(a) >= kClose) ? 1.0 : 0.0; }
Fn1 milkDropVariant(Fn1 f) { return f == fNot ? mdNot : nullptr; }
double fSin(double a) { return std::sin(a); }
double fCos(double a) { return std::cos(a); }
double fTan(double a) { return std::tan(a); }
double fAsin(double a) { return std::asin(a); }
double fAcos(double a) { return std::acos(a); }
double fAtan(double a) { return std::atan(a); }
double fSqr(double a) { return a * a; }
double fSqrt(double a) { return std::sqrt(std::fabs(a)); }
double fExp(double a) { return std::exp(a); }
double fLog(double a) { return a <= 0.0 ? 0.0 : std::log(a); }
double fLog10(double a) { return a <= 0.0 ? 0.0 : std::log10(a); }
double fAbs(double a) { return std::fabs(a); }
double fSign(double a) { return a == 0.0 ? 0.0 : (a < 0.0 ? -1.0 : 1.0); }
double fFloor(double a) { return std::floor(a); }
double fCeil(double a) { return std::ceil(a); }
double fInvsqrt(double a) {  // the fast inverse square root, as MilkDrop (double version)
    std::uint64_t i;
    double y = a;
    std::memcpy(&i, &y, sizeof i);
    i = 0x5fe6eb50c7b537a9ULL - (i >> 1);
    std::memcpy(&y, &i, sizeof y);
    y = y * (1.5 - (a * 0.5 * y * y));
    return std::isnan(y) ? 0.0 : y;
}

// --- lexer ---

enum class Tok {
    End, Num, Ident, LParen, RParen, LBrack, RBrack, Comma, Semi, Question, Colon,
    Plus, Minus, Star, Slash, Percent, Caret, Bang, Amp, Pipe, AndAnd, OrOr,
    Eq, Ne, Lt, Gt, Le, Ge,
    Assign, AddAssign, SubAssign, MulAssign, DivAssign, ModAssign, PowAssign, AndAssign, OrAssign,
    Error,
};

struct Token {
    Tok kind = Tok::End;
    double num = 0.0;
    std::string text;
    std::size_t pos = 0;
};

class Lexer {
public:
    explicit Lexer(std::string_view s) : s_(s) {}

    Token next() {
        skipSpaceAndComments();
        Token t;
        t.pos = i_;
        if (i_ >= s_.size()) return t;
        const char c = s_[i_];
        if (std::isdigit(static_cast<unsigned char>(c)) || c == '.') return number(t);  // a lone '.' is 0
        if (std::isalpha(static_cast<unsigned char>(c)) || c == '_') {
            std::size_t j = i_;
            while (j < s_.size() && (std::isalnum(static_cast<unsigned char>(s_[j])) || s_[j] == '_')) ++j;
            t.kind = Tok::Ident;
            t.text = lower(s_.substr(i_, j - i_));
            i_ = j;
            return t;
        }
        if (c == '$') return dollar(t);
        auto two = [&](char a, char b) { return c == a && i_ + 1 < s_.size() && s_[i_ + 1] == b; };
        struct P { char a, b; Tok k; };
        static constexpr P pairs[] = {
            {'&', '&', Tok::AndAnd}, {'|', '|', Tok::OrOr}, {'=', '=', Tok::Eq}, {'!', '=', Tok::Ne},
            {'<', '=', Tok::Le}, {'>', '=', Tok::Ge}, {'+', '=', Tok::AddAssign}, {'-', '=', Tok::SubAssign},
            {'*', '=', Tok::MulAssign}, {'/', '=', Tok::DivAssign}, {'%', '=', Tok::ModAssign},
            {'^', '=', Tok::PowAssign}, {'&', '=', Tok::AndAssign}, {'|', '=', Tok::OrAssign},
        };
        for (const P& p : pairs) {
            if (two(p.a, p.b)) {
                i_ += 2;
                t.kind = p.k;
                return t;
            }
        }
        ++i_;
        switch (c) {
            case '(': t.kind = Tok::LParen; break;
            case ')': t.kind = Tok::RParen; break;
            case '[': t.kind = Tok::LBrack; break;
            case ']': t.kind = Tok::RBrack; break;
            case ',': t.kind = Tok::Comma; break;
            case ';': t.kind = Tok::Semi; break;
            case '?': t.kind = Tok::Question; break;
            case ':': t.kind = Tok::Colon; break;
            case '+': t.kind = Tok::Plus; break;
            case '-': t.kind = Tok::Minus; break;
            case '*': t.kind = Tok::Star; break;
            case '/': t.kind = Tok::Slash; break;
            case '%': t.kind = Tok::Percent; break;
            case '^': t.kind = Tok::Caret; break;
            case '!': t.kind = Tok::Bang; break;
            case '&': t.kind = Tok::Amp; break;
            case '|': t.kind = Tok::Pipe; break;
            case '=': t.kind = Tok::Assign; break;
            case '<': t.kind = Tok::Lt; break;
            case '>': t.kind = Tok::Gt; break;
            default:
                t.kind = Tok::Error;
                t.text = std::string(1, c);
                break;
        }
        return t;
    }

private:
    void skipSpaceAndComments() {
        for (;;) {
            while (i_ < s_.size() && (std::isspace(static_cast<unsigned char>(s_[i_])) || s_[i_] == '`')) ++i_;
            if (i_ + 1 < s_.size() && s_[i_] == '/' && s_[i_ + 1] == '/') {
                while (i_ < s_.size() && s_[i_] != '\n') ++i_;
                continue;
            }
            if (i_ + 1 < s_.size() && s_[i_] == '/' && s_[i_ + 1] == '*') {
                const auto e = s_.find("*/", i_ + 2);
                i_ = e == std::string_view::npos ? s_.size() : e + 2;
                continue;
            }
            return;
        }
    }

    Token number(Token& t) {
        std::size_t j = i_;
        while (j < s_.size() && (std::isdigit(static_cast<unsigned char>(s_[j])) || s_[j] == '.')) ++j;
        if (j < s_.size() && (s_[j] == 'e' || s_[j] == 'E')) {
            std::size_t k = j + 1;
            if (k < s_.size() && (s_[k] == '+' || s_[k] == '-')) ++k;
            if (k < s_.size() && std::isdigit(static_cast<unsigned char>(s_[k]))) {
                while (k < s_.size() && std::isdigit(static_cast<unsigned char>(s_[k]))) ++k;
                j = k;
            }
        }
        std::string text(s_.substr(i_, j - i_));
        // "1.2.3" style junk: strtod reads the valid prefix, the rest is skipped like MilkDrop's lenient parser.
        t.kind = Tok::Num;
        t.num = std::strtod(text.c_str(), nullptr);
        i_ = j;
        return t;
    }

    Token dollar(Token& t) {
        std::size_t j = i_ + 1;
        if (j < s_.size() && s_[j] == '\'') {  // $'c'
            if (j + 2 < s_.size() && s_[j + 2] == '\'') {
                t.kind = Tok::Num;
                t.num = double(static_cast<unsigned char>(s_[j + 1]));
                i_ = j + 3;
                return t;
            }
        }
        std::size_t k = j;
        while (k < s_.size() && (std::isalnum(static_cast<unsigned char>(s_[k])) || s_[k] == '_')) ++k;
        const std::string name = lower(s_.substr(j, k - j));
        i_ = k;
        t.kind = Tok::Num;
        if (name == "pi") t.num = 3.141592653589793;
        else if (name == "e") t.num = 2.71828183;
        else if (name == "phi") t.num = 1.61803399;
        else if (name.size() > 1 && name[0] == 'x') t.num = double(std::strtoull(name.c_str() + 1, nullptr, 16));
        else {
            t.kind = Tok::Error;
            t.text = "$" + name;
        }
        return t;
    }

    std::string_view s_;
    std::size_t i_ = 0;
};

// --- parser ---

struct ParseError {
    std::string msg;
    std::size_t pos;
};

// Binding powers (higher binds tighter), as projectm-eval's grammar.
enum Prec : int {
    kAssign = 1, kOpAssign = 2, kTernary = 3, kOrOr = 4, kAndAnd = 5, kBitOr = 6, kBitAnd = 7, kEquality = 8,
    kGreater = 9, kLess = 10, kAdd = 11, kMul = 12, kMod = 13, kNot = 14, kPow = 15, kUnary = 16,
};

class Parser {
public:
    Parser(Context& ctx, std::string_view code) : ctx_(ctx), lex_(code) { advance(); }

    NodeP program() {
        NodeP n = list();
        if (tok_.kind != Tok::End) fail("unexpected token");
        return n;
    }

private:
    [[noreturn]] void fail(const std::string& msg) { throw ParseError{msg, tok_.pos}; }

    void advance() {
        tok_ = lex_.next();
        if (tok_.kind == Tok::Error) fail("unexpected character '" + tok_.text + "'");
    }

    void expect(Tok k, const char* what) {
        if (tok_.kind != k) fail(std::string("expected ") + what);
        advance();
    }

    // instruction-list: statements separated by ';' (empty ones allowed). Empty list = 0.
    NodeP list() {
        auto seq = std::make_unique<Seq>();
        for (;;) {
            if (tok_.kind == Tok::Semi) {
                advance();
                continue;
            }
            if (tok_.kind == Tok::End || tok_.kind == Tok::RParen || tok_.kind == Tok::Comma ||
                tok_.kind == Tok::RBrack || tok_.kind == Tok::Colon) {
                break;
            }
            seq->items.push_back(expr(0));
            if (tok_.kind != Tok::Semi) break;
        }
        if (seq->items.empty()) return std::make_unique<Const>(0.0);
        if (seq->items.size() == 1) return std::move(seq->items[0]);
        return seq;
    }

    static int infixPrec(Tok k) {
        switch (k) {
            case Tok::Assign: return kAssign;
            case Tok::AddAssign: case Tok::SubAssign: case Tok::MulAssign: case Tok::DivAssign:
            case Tok::ModAssign: case Tok::PowAssign: case Tok::AndAssign: case Tok::OrAssign: return kOpAssign;
            case Tok::Question: return kTernary;
            case Tok::OrOr: return kOrOr;
            case Tok::AndAnd: return kAndAnd;
            case Tok::Pipe: return kBitOr;
            case Tok::Amp: return kBitAnd;
            case Tok::Eq: case Tok::Ne: return kEquality;
            case Tok::Gt: case Tok::Ge: return kGreater;
            case Tok::Lt: case Tok::Le: return kLess;
            case Tok::Plus: case Tok::Minus: return kAdd;
            case Tok::Star: case Tok::Slash: return kMul;
            case Tok::Percent: return kMod;
            case Tok::Caret: return kPow;
            default: return -1;
        }
    }

    NodeP expr(int minPrec) {
        NodeP lhs = prefix();
        for (;;) {
            if (tok_.kind == Tok::LBrack) {  // postfix: binds tightest
                advance();
                NodeP idx = std::move(lhs);
                if (tok_.kind != Tok::RBrack) idx = std::make_unique<Bin>(std::move(idx), list(), op(fAdd));
                expect(Tok::RBrack, "']'");
                lhs = std::make_unique<Mem>(std::move(idx), &ctx_.mem());
                continue;
            }
            const Tok k = tok_.kind;
            const int p = infixPrec(k);
            if (p < 0) break;
            // left-associative operators continue only while they bind tighter than minPrec, right-associative
            // ones (assignments, ?:) also at the same level
            if (rightAssoc(p) ? p < minPrec : p <= minPrec) break;
            advance();
            if (k == Tok::Question) {
                NodeP t = expr(0);
                expect(Tok::Colon, "':'");
                NodeP f = expr(kTernary);
                lhs = std::make_unique<If>(std::move(lhs), std::move(t), std::move(f), &ctx_.globals().projectM);
                continue;
            }
            NodeP rhs = expr(p);
            lhs = combine(k, std::move(lhs), std::move(rhs));
        }
        return lhs;
    }

    static bool rightAssoc(int p) { return p == kAssign || p == kOpAssign || p == kTernary; }

    NodeP combine(Tok k, NodeP a, NodeP b) const {
        switch (k) {
            case Tok::Assign: return std::make_unique<Assign>(std::move(a), std::move(b));
            case Tok::AddAssign: return std::make_unique<OpAssign>(std::move(a), std::move(b), op(fAdd));
            case Tok::SubAssign: return std::make_unique<OpAssign>(std::move(a), std::move(b), op(fSub));
            case Tok::MulAssign: return std::make_unique<OpAssign>(std::move(a), std::move(b), op(fMul));
            case Tok::DivAssign: return std::make_unique<OpAssign>(std::move(a), std::move(b), op(fDiv));
            case Tok::ModAssign: return std::make_unique<OpAssign>(std::move(a), std::move(b), op(fMod));
            case Tok::PowAssign: return std::make_unique<OpAssign>(std::move(a), std::move(b), op(fPow));
            case Tok::AndAssign: return std::make_unique<OpAssign>(std::move(a), std::move(b), op(fBitAnd));
            case Tok::OrAssign: return std::make_unique<OpAssign>(std::move(a), std::move(b), op(fBitOr));
            case Tok::OrOr: return std::make_unique<OrOp>(std::move(a), std::move(b));
            case Tok::AndAnd: return std::make_unique<AndOp>(std::move(a), std::move(b));
            case Tok::Pipe: return std::make_unique<Bin>(std::move(a), std::move(b), op(fBitOr));
            case Tok::Amp: return std::make_unique<Bin>(std::move(a), std::move(b), op(fBitAnd));
            case Tok::Eq: return std::make_unique<Bin>(std::move(a), std::move(b), op(fEq));
            case Tok::Ne: return std::make_unique<Bin>(std::move(a), std::move(b), op(fNe));
            case Tok::Lt: return std::make_unique<Bin>(std::move(a), std::move(b), op(fLt));
            case Tok::Gt: return std::make_unique<Bin>(std::move(a), std::move(b), op(fGt));
            case Tok::Le: return std::make_unique<Bin>(std::move(a), std::move(b), op(fLe));
            case Tok::Ge: return std::make_unique<Bin>(std::move(a), std::move(b), op(fGe));
            case Tok::Plus: return std::make_unique<Bin>(std::move(a), std::move(b), op(fAdd));
            case Tok::Minus: return std::make_unique<Bin>(std::move(a), std::move(b), op(fSub));
            case Tok::Star: return std::make_unique<Bin>(std::move(a), std::move(b), op(fMul));
            case Tok::Slash: return std::make_unique<Bin>(std::move(a), std::move(b), op(fDiv));
            case Tok::Percent: return std::make_unique<Bin>(std::move(a), std::move(b), op(fMod));
            case Tok::Caret: return std::make_unique<Bin>(std::move(a), std::move(b), op(fPow));
            default: return a;
        }
    }

    NodeP prefix() {
        switch (tok_.kind) {
            case Tok::Num: {
                const double v = tok_.num;
                advance();
                return std::make_unique<Const>(v);
            }
            case Tok::Minus: advance(); return std::make_unique<Un>(expr(kUnary), op1(fNeg));
            case Tok::Plus: advance(); return expr(kUnary);
            case Tok::Bang: advance(); return std::make_unique<Un>(expr(kNot), op1(fNot));
            case Tok::LParen: {
                advance();
                NodeP n = list();
                expect(Tok::RParen, "')'");
                return n;
            }
            case Tok::Ident: return identifier();
            case Tok::End: fail("unexpected end of code");
            default: fail("unexpected token");
        }
    }

    NodeP identifier() {
        const std::string name = tok_.text;
        advance();
        if (name == "gmem" && tok_.kind == Tok::LBrack) {
            advance();
            NodeP idx = tok_.kind == Tok::RBrack ? std::make_unique<Const>(0.0) : list();
            expect(Tok::RBrack, "']'");
            return std::make_unique<Mem>(std::move(idx), &ctx_.globals().gmem);
        }
        if (tok_.kind != Tok::LParen) return std::make_unique<Var>(ctx_.var(name));
        advance();
        std::vector<NodeP> args;
        if (tok_.kind != Tok::RParen) {
            for (;;) {
                args.push_back(list());
                if (tok_.kind == Tok::Comma) {
                    advance();
                    continue;
                }
                break;
            }
        }
        expect(Tok::RParen, "')'");
        return call(name, std::move(args));
    }

    NodeP call(std::string name, std::vector<NodeP> a) {
        // The names the parser gives operators internally are callable too (a few presets use them).
        struct Alias { const char* from; const char* to; };
        static constexpr Alias aliases[] = {
            {"_if", "if"}, {"_set", "assign"}, {"_mem", "megabuf"}, {"_gmem", "gmegabuf"}, {"_not", "bnot"},
            {"_equal", "equal"}, {"_above", "above"}, {"_below", "below"},
        };
        for (const Alias& al : aliases) {
            if (name == al.from) name = al.to;
        }
        struct Op2 { const char* n; Tok k; };
        static constexpr Op2 ops[] = {
            {"_aboeq", Tok::Ge}, {"_beleq", Tok::Le}, {"_noteq", Tok::Ne}, {"_add", Tok::Plus}, {"_sub", Tok::Minus},
            {"_mul", Tok::Star}, {"_div", Tok::Slash}, {"_mod", Tok::Percent}, {"_and", Tok::AndAnd},
            {"_or", Tok::OrOr}, {"_addop", Tok::AddAssign}, {"_subop", Tok::SubAssign}, {"_mulop", Tok::MulAssign},
            {"_divop", Tok::DivAssign}, {"_modop", Tok::ModAssign}, {"_powop", Tok::PowAssign},
            {"_andop", Tok::AndAssign}, {"_orop", Tok::OrAssign},
        };
        for (const Op2& o : ops) {
            if (name == o.n) {
                if (a.size() != 2) fail(name + "() takes 2 argument(s)");
                return combine(o.k, std::move(a[0]), std::move(a[1]));
            }
        }
        if (name == "_neg") {
            if (a.size() != 1) fail("_neg() takes 1 argument(s)");
            return std::make_unique<Un>(std::move(a[0]), op1(fNeg));
        }
        auto need = [&](std::size_t n) {
            if (a.size() != n) fail(name + "() takes " + std::to_string(n) + " argument(s)");
        };
        struct F1 { const char* n; Fn1 f; };
        static constexpr F1 f1[] = {
            {"sin", fSin}, {"cos", fCos}, {"tan", fTan}, {"asin", fAsin}, {"acos", fAcos}, {"atan", fAtan},
            {"sqr", fSqr}, {"sqrt", fSqrt}, {"exp", fExp}, {"log", fLog}, {"log10", fLog10}, {"abs", fAbs},
            {"sign", fSign}, {"floor", fFloor}, {"int", fFloor}, {"ceil", fCeil}, {"invsqrt", fInvsqrt},
            {"bnot", fNot},
        };
        for (const F1& f : f1) {
            if (name == f.n) {
                need(1);
                return std::make_unique<Un>(std::move(a[0]), op1(f.f));
            }
        }
        struct F2 { const char* n; Fn2 f; };
        static constexpr F2 f2[] = {
            {"atan2", fAtan2}, {"pow", fPow}, {"min", fMin}, {"max", fMax}, {"sigmoid", fSigmoid},
            {"band", fBand}, {"bor", fBor}, {"equal", fEq}, {"above", fGt}, {"below", fLt},
        };
        for (const F2& f : f2) {
            if (name == f.n) {
                need(2);
                return std::make_unique<Bin>(std::move(a[0]), std::move(a[1]), op(f.f));
            }
        }
        if (name == "if") {
            need(3);
            return std::make_unique<If>(std::move(a[0]), std::move(a[1]), std::move(a[2]), &ctx_.globals().projectM);
        }
        if (name == "assign") {
            need(2);
            return std::make_unique<Assign>(std::move(a[0]), std::move(a[1]));
        }
        if (name == "loop") {
            need(2);
            return std::make_unique<Loop>(std::move(a[0]), std::move(a[1]));
        }
        if (name == "while") {
            need(1);
            return std::make_unique<While>(std::move(a[0]));
        }
        if (name == "exec2" || name == "exec3") {
            need(name == "exec2" ? 2 : 3);
            auto s = std::make_unique<Seq>();
            for (auto& n : a) s->items.push_back(std::move(n));
            return s;
        }
        if (name == "rand") {
            need(1);
            return std::make_unique<Rand>(std::move(a[0]), &ctx_.rng());
        }
        if (name == "megabuf") {
            need(1);
            return std::make_unique<Mem>(std::move(a[0]), &ctx_.mem());
        }
        if (name == "gmegabuf") {
            need(1);
            return std::make_unique<Mem>(std::move(a[0]), &ctx_.globals().gmem);
        }
        if (name == "freembuf") {  // a no-op in MilkDrop too
            need(1);
            return std::move(a[0]);
        }
        if (name == "memcpy") {
            need(3);
            return std::make_unique<MemCpy>(std::move(a[0]), std::move(a[1]), std::move(a[2]), &ctx_.mem());
        }
        if (name == "memset") {
            need(3);
            return std::make_unique<MemSet>(std::move(a[0]), std::move(a[1]), std::move(a[2]), &ctx_.mem());
        }
        fail("unknown function " + name + "()");
    }

    Context& ctx_;
    Op2 op(Fn2 f) const { return Op2(f, &ctx_.globals().projectM); }
    Op1 op1(Fn1 f) const { return Op1(f, &ctx_.globals().projectM); }
    Lexer lex_;
    Token tok_;
};

}  // namespace

// --- Program --------------------------------------------------------------------------------------------------------

Program::Program() = default;
Program::~Program() = default;
Program::Program(Program&&) noexcept = default;
Program& Program::operator=(Program&&) noexcept = default;

Program Program::compile(Context& ctx, std::string_view code) {
    Program p;
    bool blank = true;
    for (char c : code) {
        if (!std::isspace(static_cast<unsigned char>(c))) {
            blank = false;
            break;
        }
    }
    if (blank) return p;
    try {
        Parser parser(ctx, code);
        p.root_ = parser.program();
    } catch (const ParseError& e) {
        p.root_.reset();
        // line:column of the error
        int line = 1, col = 1;
        for (std::size_t i = 0; i < e.pos && i < code.size(); ++i) {
            if (code[i] == '\n') {
                ++line;
                col = 1;
            } else {
                ++col;
            }
        }
        p.error_ = e.msg + " (line " + std::to_string(line) + ", column " + std::to_string(col) + ")";
    }
    return p;
}

double Program::run() const { return root_ ? root_->eval() : 0.0; }

}  // namespace reforce::milk::eel
