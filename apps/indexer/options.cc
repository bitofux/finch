/*
 * PROJECT : FINCH
 * FILE    : options.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-25
 * BRIEF   : finch-indexer命令行选项解析
 */
#include "options.hpp"

#include <charconv>
#include <cstdint>
#include <string>
#include <string_view>

#include <finch/document/document_url.hpp>

namespace finch::indexer {

namespace {

constexpr const char *help =
    R"(用法：finch-indexer --output <父目录> --version <版本> --build-version <身份> --input <目录> [选项]

必需选项：
  --output <父目录>             已存在的快照发布父目录
  --version <版本>              快照版本，uint64 十进制
  --build-version <身份>        1–128 字节 ASCII [A-Za-z0-9._+-]
  --input <目录>                语料目录（.txt / .html / .htm）
  --base-url <前缀>             文档托管前缀（http(s)://开头，无空白）；所有文档的 url 为
                                “前缀 + 相对路径（逐段百分号编码）”，TXT 与 HTML 一律覆盖页面自带链接；
                                换前缀即生成不相容的新快照；在线服务拒绝加载缺链接的快照

分词选项：
  --tokenizer english|cppjieba  分词器（默认 english）
  --stopwords <文件>            停用词表（可重复）
  --cppjieba-dictionary <文件>  cppjieba 主词典（cppjieba 时必需）
  --cppjieba-model <文件>       cppjieba HMM 模型（cppjieba 时必需）
  --cppjieba-user-dictionary <文件>  cppjieba 用户词典（可选）
  --cppjieba-hmm on|off         cppjieba HMM 开关（默认 on）

去重选项：
  --dedup-distance <0..64>      SimHash 汉明距离阈值（默认 3）

其他：
  --help                        显示帮助
)";

// 解析规范十进制 uint64
bool parse_number(std::string_view text, std::uint64_t &out) noexcept {
    if (text.empty() || (text.size() > 1 && text.front() == '0')) {
        return false;
    }
    const auto result = std::from_chars(text.data(), text.data() + text.size(), out);
    return result.ec == std::errc{} && result.ptr == text.data() + text.size();
}

} // namespace

const char *usage() noexcept {
    return help;
}

ParseResult parse_arguments(int argc, char **argv) {
    ParseResult result;
    Options options;
    bool has_output = false;
    bool has_version = false;
    bool has_build = false;
    bool has_input = false;
    bool has_base_url = false;

    const auto fail = [&](std::string message) {
        result.error = std::move(message);
        return result;
    };

    for (int i = 1; i < argc; ++i) {
        const std::string_view flag = argv[i];
        if (flag == "--help") {
            result.help = true;
            result.ok = true;
            return result;
        }
        if (i + 1 >= argc) {
            return fail("option requires a value: " + std::string(flag));
        }
        const std::string value = argv[++i];

        if (flag == "--output") {
            options.output = value;
            has_output = !value.empty();
        } else if (flag == "--input") {
            options.input = value;
            has_input = !value.empty();
        } else if (flag == "--build-version") {
            options.build_version = value;
            has_build = !value.empty();
        } else if (flag == "--version") {
            if (!parse_number(value, options.version)) {
                return fail("--version must be a canonical non-negative integer");
            }
            has_version = true;
        } else if (flag == "--tokenizer") {
            if (value != "english" && value != "cppjieba") {
                return fail("--tokenizer must be english or cppjieba");
            }
            options.tokenizer = value;
        } else if (flag == "--stopwords") {
            options.stopwords.push_back(value);
        } else if (flag == "--cppjieba-dictionary") {
            options.dictionary = value;
        } else if (flag == "--cppjieba-model") {
            options.model = value;
        } else if (flag == "--cppjieba-user-dictionary") {
            options.user_dictionary = value;
        } else if (flag == "--cppjieba-hmm") {
            if (value != "on" && value != "off") {
                return fail("--cppjieba-hmm must be on or off");
            }
            options.hmm = value == "on";
        } else if (flag == "--dedup-distance") {
            std::uint64_t distance = 0;
            if (!parse_number(value, distance) || distance > 64) {
                return fail("--dedup-distance must be in 0..64");
            }
            options.dedup_distance = static_cast<std::uint32_t>(distance);
        } else if (flag == "--base-url") {
            if (!document::is_valid_base_url(value)) {
                return fail("--base-url must start with http:// or https://, contain no "
                            "whitespace or control characters, and be at most 2048 bytes");
            }
            options.base_url = value;
            has_base_url = true;
        } else {
            return fail("unknown option: " + std::string(flag));
        }
    }

    if (!has_output || !has_version || !has_build || !has_input || !has_base_url) {
        return fail("--output, --version, --build-version, --input and --base-url are required");
    }
    if (options.tokenizer == "cppjieba" && (options.dictionary.empty() || options.model.empty())) {
        return fail("cppjieba tokenizer requires --cppjieba-dictionary and --cppjieba-model");
    }

    result.options = std::move(options);
    result.ok = true;
    return result;
}

} // namespace finch::indexer
