#pragma once

#include <cstdarg>
#include <cstdio>
#include <functional>
#include <string>
#include <vector>

/// Minimal test runner. Every check prints what was measured, pass or fail, so
/// the log doubles as the measurement report.
namespace test
{

struct Case { std::string group; std::function<void()> run; };

inline std::vector<Case>& cases() { static std::vector<Case> c; return c; }
inline int& failures()            { static int n = 0; return n; }
inline int& checks()              { static int n = 0; return n; }

struct Register
{
    Register (const char* group, std::function<void()> run) { cases().push_back ({ group, std::move (run) }); }
};

inline bool check (bool ok, const char* format, ...)
{
    char text[512];
    va_list args;
    va_start (args, format);
    std::vsnprintf (text, sizeof text, format, args);
    va_end (args);
    ++checks();
    if (! ok) ++failures();
    std::printf ("  %s  %s\n", ok ? "ok  " : "FAIL", text);
    std::fflush (stdout);
    return ok;
}

inline void info (const char* format, ...)
{
    char text[512];
    va_list args;
    va_start (args, format);
    std::vsnprintf (text, sizeof text, format, args);
    va_end (args);
    std::printf ("        %s\n", text);
}

/// Runs all groups, or only the ones named on the command line.
inline int main (int argc, char** argv)
{
    for (const auto& c : cases())
    {
        bool wanted = argc < 2;
        for (int i = 1; i < argc; ++i) wanted = wanted || c.group == argv[i];
        if (! wanted) continue;
        std::printf ("[%s]\n", c.group.c_str());
        c.run();
    }
    std::printf ("%d checks, %d failed\n", checks(), failures());
    return failures() == 0 && checks() > 0 ? 0 : 1;
}

} // namespace test

#define TEST_JOIN2(a, b) a##b
#define TEST_JOIN(a, b) TEST_JOIN2 (a, b)
#define TEST_GROUP(name)                                                                       \
    static void TEST_JOIN (testBody, __LINE__)();                                              \
    static const test::Register TEST_JOIN (testRegister, __LINE__) { name, TEST_JOIN (testBody, __LINE__) }; \
    static void TEST_JOIN (testBody, __LINE__)()
