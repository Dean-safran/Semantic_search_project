#pragma once

#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <random>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace ingestion_test {
namespace fs = std::filesystem;

inline void check(bool ok, const std::string& message) {
    if (!ok) throw std::runtime_error(message);
}

template <class Exception, class F>
void check_throws(F&& f, const std::string& message) {
    try {
        f();
    } catch (const Exception&) {
        return;
    }
    throw std::runtime_error("expected an exception: " + message);
}

struct TempDir {
    fs::path path = fs::temp_directory_path() / ("semantic-ingestion-" + std::to_string(std::random_device{}()));
    TempDir() {
        if (!fs::create_directory(path)) throw std::runtime_error("temporary directory collision");
    }
    ~TempDir() {
        std::error_code ignored;
        fs::permissions(path, fs::perms::owner_all, fs::perm_options::add, ignored);
        fs::remove_all(path, ignored);
    }
    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;
};

inline void write_file(const fs::path& path, const std::string& bytes) {
    std::ofstream out(path, std::ios::binary);
    out.exceptions(std::ios::badbit | std::ios::failbit);
    out << bytes;
}

inline std::string file_bytes(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("cannot open " + path.string());
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

using Test = std::pair<const char*, void (*)()>;

inline int run(const std::vector<Test>& tests) {
    int failed = 0;
    for (const auto& [name, test] : tests) {
        try {
            test();
            std::cout << "ok   " << name << '\n';
        } catch (const std::exception& e) {
            ++failed;
            std::cout << "FAIL " << name << ": " << e.what() << '\n';
        }
    }
    std::cout << tests.size() - static_cast<std::size_t>(failed) << '/' << tests.size() << " passed\n";
    return failed == 0 ? 0 : 1;
}
}
