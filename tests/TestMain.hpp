#pragma once

// Minimal test framework: no external dependencies (per repo guidance).
#include <functional>
#include <iostream>
#include <string>
#include <vector>

namespace metatest {

struct TestCase {
    std::string name;
    std::function<void()> fn;
};

inline std::vector<TestCase>& tests() {
    static std::vector<TestCase> t;
    return t;
}

inline int& failures() {
    static int f = 0;
    return f;
}

struct Registrar {
    Registrar(const std::string& name, std::function<void()> fn) {
        tests().push_back({name, std::move(fn)});
    }
};

#define TEST(name)                                                        \
    static void metatest_##name();                                        \
    static ::metatest::Registrar metatest_reg_##name(#name,               \
                                                    metatest_##name);      \
    static void metatest_##name()

#define CHECK(cond)                                                       \
    do {                                                                  \
        if (!(cond)) {                                                    \
            std::cerr << "    CHECK failed: " #cond " (" << __FILE__ << ":" \
                      << __LINE__ << ")\n";                                \
            ++::metatest::failures();                                      \
        }                                                                  \
    } while (0)

#define CHECK_EQ(a, b)                                                    \
    do {                                                                  \
        auto metatest_a_ = (a);                                            \
        auto metatest_b_ = (b);                                                  \
        if (!(metatest_a_ == metatest_b_)) {                              \
            std::cerr << "    CHECK_EQ failed: " #a " == " #b " ("         \
                      << __FILE__ << ":" << __LINE__ << ")\n";              \
            ++::metatest::failures();                                      \
        }                                                                  \
    } while (0)

inline int runAll(const std::string& suite) {
    std::cout << "[== " << suite << " ==]\n";
    int ran = 0;
    for (const auto& t : tests()) {
        int before = failures();
        std::cout << "  " << t.name << " ... ";
        try {
            t.fn();
        } catch (const std::exception& e) {
            std::cerr << "EXCEPTION: " << e.what() << "\n";
            ++failures();
        }
        if (failures() == before) {
            std::cout << "ok\n";
        } else {
            std::cout << "FAILED\n";
        }
        ++ran;
    }
    std::cout << ran << " tests, " << failures() << " failure(s)\n";
    return failures() == 0 ? 0 : 1;
}

} // namespace metatest
