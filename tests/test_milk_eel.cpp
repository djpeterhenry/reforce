// MilkDrop expression language (milk/Eel): syntax, precedence, MilkDrop's numeric quirks, references, loops, memory.
#include <doctest/doctest.h>

#include <cmath>
#include <random>
#include <string>

#include "milk/Eel.hpp"

using namespace reforce::milk::eel;

namespace {

struct Env {
    Globals g;
    Context ctx{&g};
    double run(const std::string& code) {
        Program p = Program::compile(ctx, code);
        REQUIRE_MESSAGE(p.ok(), p.error());
        return p.run();
    }
    double v(const char* name) { return *ctx.var(name); }
};

}  // namespace

TEST_CASE("milk eel: numbers, variables, statements") {
    Env e;
    CHECK(e.run("1+2*3") == 7);
    CHECK(e.run("x = 2; y = x * 3; y + 1") == 7);
    CHECK(e.v("y") == 6);
    CHECK(e.run("X = 5; x") == 5);  // case-insensitive
    CHECK(e.run(".5 + 1.5e1 + 2.") == doctest::Approx(17.5));
    CHECK(e.run("$PI") == doctest::Approx(3.14159265358979));
    CHECK(e.run("$xff + $'a'") == 255 + 97);
    CHECK(e.run("unset_var") == 0);
    CHECK(e.run(";;a = 1;;") == 1);  // empty statements
    CHECK(e.run("// comment\n b = 2; /* block\n comment */ b") == 2);
    CHECK(e.run("`c = 3; c") == 3);  // a shader-style backtick is whitespace
    CHECK(e.run("") == 0);
}

TEST_CASE("milk eel: precedence and associativity (projectm-eval's grammar)") {
    Env e;
    CHECK(e.run("-2^2") == 4);           // unary minus binds tighter than ^
    CHECK(e.run("2^3^2") == 64);         // ^ is left-associative
    CHECK(e.run("2*7%4") == 6);          // % binds tighter than *
    CHECK(e.run("!0+1") == 2);           // ! binds tighter than +
    CHECK(e.run("!2^0") == 0);           // ...but looser than ^: !(2^0)
    CHECK(e.run("1 || 0 && 0") == 1);    // && tighter than ||
    CHECK(e.run("3 | 4 & 6") == 7);      // & tighter than |
    CHECK(e.run("1 < 2 == 1") == 1);
    CHECK(e.run("a = b = 3; a + b") == 6);  // assignments are right-associative
    CHECK(e.run("c = 1 ? 2 : 3") == 2);
    CHECK(e.run("d = 0 ? 2 : 0 ? 4 : 5") == 5);
    CHECK(e.run("x = 1; x += 2; x *= 3; x -= 1; x /= 2; x") == 4);
    CHECK(e.run("x = 7; x %= 4; x") == 3);
    CHECK(e.run("x = 2; x ^= 3; x") == 8);
    CHECK(e.run("(1; 2; 3) * 2") == 6);
}

TEST_CASE("milk eel: projectm-eval's numeric rules (the code choice's projectM side)") {
    Env e;
    e.g.projectM = true;
    CHECK(e.run("5/0") == 0);
    CHECK(e.run("x = 5; x /= 0; x") == 0);
    CHECK(e.run("7.9 % 2.5") == 1);  // integers: 7 % 2
    CHECK(e.run("5 % 0") == 0);
    CHECK(e.run("0^-1") == 0);
    CHECK(e.run("pow(-8, 1/3)") == 0);  // NaN -> 0
    CHECK(e.run("sqrt(-4)") == 2);
    CHECK(e.run("int(-1.5)") == -2);  // int() is floor()
    CHECK(e.run("1 == 1.000001") == 1);  // compares within 0.00001
    CHECK(e.run("1 != 1.000001") == 0);
    CHECK(e.run("above(2, 1) + below(2, 1) + equal(3, 3)") == 2);
    CHECK(e.run("sign(-3) + sign(0) + sign(0.1)") == 0);
    CHECK(e.run("band(1, 0.000001)") == 0);
    CHECK(e.run("bor(0, 2)") == 1);
    CHECK(e.run("bnot(0.000001)") == 1);
    CHECK(e.run("log(-1) + log10(100)") == 2);
    CHECK(e.run("invsqrt(4)") == doctest::Approx(0.5).epsilon(0.01));
    CHECK(e.run("sigmoid(0, 5)") == doctest::Approx(0.5));
    CHECK(e.run("min(2, 3) + max(2, 3) + abs(-1) + sqr(3)") == 15);
    CHECK(e.run("atan2(1, 0)") == doctest::Approx(M_PI / 2));
}

TEST_CASE("milk eel: if, short-circuit, references") {
    Env e;
    CHECK(e.run("if(1, 2, 3)") == 2);
    CHECK(e.run("n = 0; if(0, n = 5, 1); n") == 0);  // only the taken branch runs
    CHECK(e.run("n = 0; 0 && (n = 1); n") == 0);
    CHECK(e.run("n = 0; 1 || (n = 1); n") == 0);
    CHECK(e.run("n = 0; band(0, n = 1); n") == 1);  // band evaluates both
    CHECK(e.run("a = 0; b = 0; if(1, a, b) = 7; a * 10 + b") == 70);
    CHECK(e.run("a = 0; b = 0; assign(if(0, a, b), 9); b") == 9);
    CHECK(e.run("a = 0; b = 0; (1 ? a : b) = 4; a") == 4);
    CHECK(e.run("assign(1, 2)") == 2);  // assigning to a constant is discarded
    CHECK(e.run("x = sin(v = 2 * 2); v") == 4);
}

TEST_CASE("milk eel: loop, while, exec") {
    Env e;
    CHECK(e.run("s = 0; loop(10, s += 2); s") == 20);
    CHECK(e.run("s = 0; i = 0; loop(4, i += 1; s += i); s") == 10);
    CHECK(e.run("i = 0; while(i += 1; i < 5); i") == 5);
    CHECK(e.run("i = 0; while(0); i") == 0);
    CHECK(e.run("n = 0; loop(-3, n += 1); n") == 0);
    CHECK(e.run("exec2(a = 1, a + 1)") == 2);
    CHECK(e.run("exec3(a = 1, b = a + 1, a + b)") == 3);
    CHECK(e.run("n = 0; while(n += 1; 1); n") == 1 << 20);  // capped
}

TEST_CASE("milk eel: MilkDrop's x87 arithmetic (the default)") {
    Env e;
    CHECK(std::isinf(e.run("5/0")));
    CHECK(e.run("-5/0") < 0);
    CHECK(std::isnan(e.run("0/0")));
    CHECK(e.run("-7 % 3") == 1);  // on the magnitudes
    CHECK(e.run("7 % -3") == 1);
    CHECK(e.run("7.9 % 2.5") == 1);
    CHECK(e.run("5 % 0") == 0);
    CHECK(std::isnan(e.run("pow(-8, 1/3)")));
    // single precision, truncated toward zero
    CHECK(e.run("0.1 + 0.2") == 0.29999998211860657);
    CHECK(e.run("1/3") == 0.3333333134651184);
    CHECK(e.run("x = 1; x /= 3; x") == 0.3333333134651184);
    CHECK(e.run("3 | 4 & 6") == 7);
    CHECK(e.run("(-0.5)[] = 3; 0[]") == 3);  // index truncated: 0 (projectM: floor, -1, dropped)
    // NaN compares as "below" (x87 C0), so above, below, equal and bnot are true; if() needs |c| >= 0.00001
    CHECK(e.run("n = 0/0; above(n, 1) + below(n, 1) + equal(n, 1) + bnot(n)") == 4);
    CHECK(e.run("n = 0/0; (n > 1) + (n < 1) + (n == 1) + (n != 1) + !n + (n >= 1) + (n <= 1)") == 4);
    CHECK(e.run("if(0/0, 1, 2)") == 2);
    CHECK(e.run("0.000001 ? 1 : 2") == 2);
    CHECK(std::isnan(e.run("min(0/0, 1)")));
    CHECK(e.run("min(1, 0/0)") == 1);
    e.g.projectM = true;
    CHECK(e.run("0.1 + 0.2") == 0.1 + 0.2);
    CHECK(e.run("(-0.4)[] = 4; 0[]") == 3);
    CHECK(e.run("0.000001 ? 1 : 2") == 1);
}

TEST_CASE("milk eel: megabuf, gmegabuf, regNN") {
    Globals g;
    Context a(&g), b(&g);
    auto run = [](Context& c, const char* code) {
        Program p = Program::compile(c, code);
        REQUIRE_MESSAGE(p.ok(), p.error());
        return p.run();
    };
    CHECK(run(a, "10[] = 3; 10[]") == 3);
    CHECK(run(a, "10[2] = 4; 12[]") == 4);
    CHECK(run(a, "megabuf(12)") == 4);
    CHECK(run(a, "megabuf(20) = 5; 20[]") == 5);
    CHECK(run(a, "9.999995[]") == 3);  // MilkDrop: + 0.00001, truncated: index 10
    CHECK(run(a, "9.99995[]") == 0);   // ...index 9
    g.projectM = true;
    CHECK(run(a, "9.99995[]") == 3);  // projectM: + 0.0001, floor: index 10
    g.projectM = false;
    CHECK(run(b, "10[]") == 0);       // megabuf is per context
    CHECK(run(a, "gmem[5] = 6; gmegabuf(7) = 8; 0") == 0);
    CHECK(run(b, "gmem[5] + gmegabuf(7)") == 14);  // gmegabuf is shared
    CHECK(run(a, "reg07 = 9; reg7 = 1; 0") == 0);
    CHECK(run(b, "reg07 + reg7") == 9);  // reg07 shared, reg7 a local variable
    CHECK(run(a, "-1[] = 5; 8388608[] = 5; -1[] + 8388608[]") == 0);  // out of range: reads 0, writes dropped
    CHECK(run(a, "memset(100, 2, 5); 100[] + 104[] + 105[]") == 4);
    CHECK(run(a, "memcpy(102, 100, 3); 0") == 0);
    CHECK(run(a, "loop(5, s += (100 + i)[]; i += 1); s") == 10);
    CHECK(run(a, "x = 3; x[1] = 2; 4[]") == 2);
}

TEST_CASE("milk eel: rand is MilkDrop's one Mersenne Twister stream") {
    Globals g;  // seeded with MilkDrop's 0x4141f00d
    Context a(&g), b(&g);
    Program pa = Program::compile(a, "rand(100)");
    Program pb = Program::compile(b, "rand(100)");
    std::mt19937 ref(0x4141f00du);  // ns-eel2's genrand_int32 is MT19937 with this seed
    for (int i = 0; i < 20; ++i) {  // both contexts draw from the one stream, in call order
        const double x = (i % 2 ? pb : pa).run();
        CHECK(x == double(std::uint32_t(ref())) * (1.0 / double(0xFFFFFFFFu)) * 100.0);
        CHECK(x >= 0.0);
        CHECK(x <= 100.0);
    }
    Program p1 = Program::compile(a, "rand(0)");  // max < 1 counts as 1
    for (int i = 0; i < 20; ++i) CHECK(p1.run() <= 1.0);
    Program pf = Program::compile(a, "rand(10.9)");  // max is floored; the result is not
    bool fraction = false;
    for (int i = 0; i < 20; ++i) {
        const double x = pf.run();
        CHECK(x <= 10.0);
        fraction = fraction || x != std::floor(x);
    }
    CHECK(fraction);
}

TEST_CASE("milk eel: syntax errors") {
    Globals g;
    Context c(&g);
    for (const char* bad : {"1 +", "(1", "sin(1, 2)", "nofunc(1)", "x = = 2", "a ? b", "#", "$bogus"}) {
        Program p = Program::compile(c, bad);
        CHECK_MESSAGE(!p.ok(), bad);
        CHECK(p.run() == 0);
    }
    Program p = Program::compile(c, "x = 1;\ny = (2;");
    CHECK(p.error().find("line 2") != std::string::npos);
}
