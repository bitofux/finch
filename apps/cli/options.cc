/*
 * PROJECT : FINCH
 * FILE    : options.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-25
 * BRIEF   : finch-cli命令行选项解析 
 */

#include "options.hpp"

#include <charconv>
#include <cstdint>
#include <string>
#include <string_view>

namespace finch::cli {

namespace {

constexpr const char *help =
    R"(用法：finch-cli SEARCH --snapshot <父目录> --version <版本> --query <文本> [选项]
      finch-cli SUGGEST --snapshot <父目录> --version <版本> --key <词键> [选项]

通用选项：
  --snapshot <父目录>           快照父目录（必需）
  --version <版本>              快照版本，uint64 十进制（必需）
  --top-k <N>                   返回条数（默认 10，1..100）
  --help                        显示帮助

SEARCH 选项：
  --query <文本>                查询文本（必需）
  --mode and|or                 词项匹配方式（默认 or）
  --tokenizer english|cppjieba  分词器（须与建库时一致）
  --stopwords <文件>            停用词表（可重复）
  --cppjieba-dictionary <文件>  cppjieba 主词典（cppjieba 时必需）
  --cppjieba-model <文件>       cppjieba HMM 模型（cppjieba 时必需）
  --cppjieba-user-dictionary <文件>  cppjieba 用户词典（可选）
  --cppjieba-hmm on|off         cppjieba HMM 开关（默认 on）
  --summary-window <N>          摘要窗口标量数（默认 160，1..4096）
  --summary-context <N>         摘要前文标量数（默认 40，须小于窗口）

SUGGEST 选项：
  --key <词键>                  词键（必需）
  --normalize-key               词键ASCII转小写并折叠空白
)";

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
    if (argc < 2) {
        result.error = "missing command (SEARCH or SUGGEST)";
        return result;
    }
    Options options;
    options.command = argv[1];
    if (options.command != "SEARCH" && options.command != "SUGGEST") {
        result.error = "command must be SEARCH or SUGGEST";
        return result;
    }

    const auto fail = [&](std::string message) {
        result.error = std::move(message);
        return result;
    };

    for (int i = 2; i < argc; ++i) {
        const std::string_view flag = argv[i];
        if (flag == "--help") {
            result.help = true;
            result.ok = true;
            return result;
        }
        if (flag == "--normalize-key") {
            options.normalize_key = true;
            continue;
        }
        if (i + 1 >= argc) {
            return fail("option requires a value: " + std::string(flag));
        }
        const std::string value = argv[++i];

        if (flag == "--snapshot") {
            options.snapshot = value;
        } else if (flag == "--version") {
            if (!parse_number(value, options.version)) {
                return fail("--version must be a canonical non-negative integer");
            }
            options.version_set = true;
        } else if (flag == "--top-k") {
            if (!parse_number(value, options.top_k) || options.top_k == 0 || options.top_k > 100) {
                return fail("--top-k must be in 1..100");
            }
        } else if (options.command == "SEARCH" && flag == "--query") {
            options.input = value;
            options.input_set = true;
        } else if (options.command == "SEARCH" && flag == "--mode") {
            if (value != "and" && value != "or") {
                return fail("--mode must be and or or");
            }
            options.mode =
                value == "and" ? finch::query::QueryMode::all : finch::query::QueryMode::any;
        } else if (options.command == "SEARCH" && flag == "--tokenizer") {
            if (value != "english" && value != "cppjieba") {
                return fail("--tokenizer must be english or cppjieba");
            }
            options.tokenizer = value;
        } else if (options.command == "SEARCH" && flag == "--stopwords") {
            options.stopwords.push_back(value);
        } else if (options.command == "SEARCH" && flag == "--cppjieba-dictionary") {
            options.dictionary = value;
        } else if (options.command == "SEARCH" && flag == "--cppjieba-model") {
            options.model = value;
        } else if (options.command == "SEARCH" && flag == "--cppjieba-user-dictionary") {
            options.user_dictionary = value;
        } else if (options.command == "SEARCH" && flag == "--cppjieba-hmm") {
            if (value != "on" && value != "off") {
                return fail("--cppjieba-hmm must be on or off");
            }
            options.hmm = value == "on";
        } else if (options.command == "SEARCH" && flag == "--summary-window") {
            if (!parse_number(value, options.summary_window) || options.summary_window == 0
                || options.summary_window > 4096) {
                return fail("--summary-window must be in 1..4096");
            }
        } else if (options.command == "SEARCH" && flag == "--summary-context") {
            if (!parse_number(value, options.summary_context)) {
                return fail("--summary-context must be a canonical non-negative integer");
            }
        } else if (options.command == "SUGGEST" && flag == "--key") {
            options.input = value;
            options.input_set = true;
        } else {
            return fail("unknown option: " + std::string(flag));
        }
    }

    if (options.snapshot.empty()) {
        return fail("--snapshot is required");
    }
    if (!options.version_set) {
        return fail("--version is required");
    }
    if (!options.input_set) {
        return fail(
            std::string("--") + (options.command == "SEARCH" ? "query" : "key") + " is required");
    }
    if (options.command == "SEARCH") {
        if (options.summary_context >= options.summary_window) {
            return fail("--summary-context must be less than --summary-window");
        }
        if (options.tokenizer == "cppjieba"
            && (options.dictionary.empty() || options.model.empty())) {
            return fail("cppjieba tokenizer requires --cppjieba-dictionary and --cppjieba-model");
        }
    }

    result.options = std::move(options);
    result.ok = true;
    return result;
}

} // namespace finch::cli
