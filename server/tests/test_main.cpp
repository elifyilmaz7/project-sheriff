// Runs the C++ server tests.
//
//   server_tests                        all tests
//   server_tests test_storage           only tests with this text in their name (more than one is possible)
//   server_tests --list                 only print the names
//
// The programs under test (sheriff_server, mock_sheriff ...) are taken from the folder of server_tests;
// another folder can be given with the SHERIFF_BUILD_DIR environment variable.
// Exit code: 0 all good, 1 something failed, 2 no test matched.
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <string>
#include <vector>

#include <ixwebsocket/IXNetSystem.h>

#include "test_framework.h"
#include "test_tools.h"

using testing::Expect;
using testing::TestCase;

int main(int argc, char** argv) {
    std::vector<std::string> filters;
    bool list = false;
    for (int i = 1; i < argc; i++) {
        std::string a = argv[i];
        if (a == "--list") list = true;
        else filters.push_back(a);
    }
    auto wanted = [&](const TestCase& t) {
        return filters.empty() || std::any_of(filters.begin(), filters.end(), [&](const std::string& f) {
                   return t.name.find(f) != std::string::npos;
               });
    };

    ix::initNetSystem();
    tools::init_programs(argc > 0 ? argv[0] : "");

    int passed = 0, skipped = 0, expected_failures = 0;
    std::vector<std::string> failed;
    const double start = tools::now();
    for (const TestCase& t : testing::all_tests()) {
        if (!wanted(t)) continue;
        if (list) {
            std::printf("%s\n", t.name.c_str());
            passed++;
            continue;
        }
        if (t.expect == Expect::SKIP) {
            std::printf("[SKIP ] %s\n        %s\n", t.name.c_str(), t.reason.c_str());
            skipped++;
            continue;
        }
        const double t0 = tools::now();
        std::string problem;
        bool check_failed = false;
        try {
            t.body();
        } catch (const testing::CheckFailed& e) {
            problem = e.what();
            check_failed = true;
        } catch (const std::exception& e) {
            problem = std::string("error: ") + e.what();
        }
        const double took = tools::now() - t0;
        if (t.expect == Expect::FAIL && check_failed) {   // an error is never the expected failure
            std::printf("[XFAIL] %s\n        %s\n", t.name.c_str(), t.reason.c_str());
            expected_failures++;
        } else {
            if (t.expect == Expect::FAIL && problem.empty())
                problem = "expected to fail but passed: remove the mark (" + t.reason + ")";
            if (problem.empty()) {
                std::printf("[ OK  ] %s (%.2f s)\n", t.name.c_str(), took);
                passed++;
            } else {
                std::printf("[FAIL ] %s (%.2f s)\n    %s\n", t.name.c_str(), took, problem.c_str());
                failed.push_back(t.name);
            }
        }
        std::fflush(stdout);
    }
    ix::uninitNetSystem();

    if (passed + skipped + expected_failures + static_cast<int>(failed.size()) == 0) {
        std::fprintf(stderr, "no test matches\n");
        return 2;
    }
    if (list) return 0;
    if (!failed.empty()) {
        std::printf("\nfailed:\n");
        for (const std::string& n : failed) std::printf("  %s\n", n.c_str());
    }
    std::printf("\n%d passed, %d failed, %d skipped, %d expected failure(s) in %.1f s\n", passed,
                static_cast<int>(failed.size()), skipped, expected_failures, tools::now() - start);
    return failed.empty() ? 0 : 1;
}
