/*
 * PROJECT : FINCH
 * FILE    : cppjieba_fixture.hpp
 * AUTHOR  : bitofux
 * DATE    : 2026-12-18
 * BRIEF   : 
 */

#ifndef CPPJIEBA_FIXTURE_HPP
#define CPPJIEBA_FIXTURE_HPP

#include <filesystem>
#include <fstream>
#include <optional>
#include <stdexcept>
#include <string>
#include <unistd.h>

#include <finch/text/cppjieba_tokenizer.hpp>

namespace finch::test {

// 合成资源：四词共301频次；未知"曙光"的HMM最优路径为B→E
inline const std::string cppjieba_dictionary = "北京 100 ns\n中国 100 ns\n中文 100 n\n单 1 n\n";

inline const std::string cppjieba_model =
    "# 原创B/E/M/S模型\n0 -100 -100 -100\n"
    "-100 0 -100 -100\n0 -100 -100 -100\n-100 0 -100 -100\n0 -100 -100 -100\n"
    "曙:0,光:0\n曙:0,光:0\n曙:0,光:0\n曙:-100,光:-100\n";

// 临时目录中的一份可写资源，析构时整体删除
class CppJiebaFixture final {
public:
    CppJiebaFixture() {
        std::string pattern =
            (std::filesystem::temp_directory_path() / "finch-cppjieba-XXXXXX").string();
        if (::mkdtemp(pattern.data()) == nullptr) {
            throw std::runtime_error("mkdtemp failed");
        }
        root = pattern;
        write("dict", cppjieba_dictionary);
        write("hmm", cppjieba_model);
        write("user", "中国北京 1000 nz\n");
    }

    ~CppJiebaFixture() noexcept {
        std::error_code error;
        std::filesystem::remove_all(root, error);
    }

    CppJiebaFixture(const CppJiebaFixture &) = delete;
    CppJiebaFixture &operator=(const CppJiebaFixture &) = delete;

    // 把内容写入临时目录中的指定文件
    void write(const std::string &name, const std::string &bytes) const {
        std::ofstream stream(root / name, std::ios::binary);
        stream.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        if (!stream) {
            throw std::runtime_error("fixture write failed");
        }
    }

    // 生成指向临时资源的配置
    [[nodiscard]] text::CppJiebaConfig config(bool use_hmm = false) const {
        return {(root / "dict").string(), (root / "hmm").string(), std::nullopt, 100000, use_hmm};
    }

    std::filesystem::path root; // 临时资源目录
};

} // namespace finch::test

#endif // CPPJIEBA_FIXTURE_HPP
