/*
 * PROJECT : FINCH
 * FILE    : cppjieba_tokenizer.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-18
 * BRIEF   : 中文分词器 
 */

#include <finch/text/cppjieba_tokenizer.hpp>

#include <charconv>
#include <climits>
#include <cmath>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include <cppjieba/MixSegment.hpp>
#include <utf8.h>

#include <finch/base/unicode.hpp>
#include <finch/io/file_read.hpp>

namespace finch::text {
namespace {

// 初始化阶段抛出，在create中统一转换为Result::failure
struct InitFailure final {
    base::Error error;
};

[[noreturn]] void reject(std::string context, std::string message) {
    throw InitFailure{{std::move(message), std::move(context)}};
}

// 路径必须是规范的绝对路径：不以/结尾，不含NUL，不含空段、.和..
bool valid_path(std::string_view path) noexcept {
    if (path.size() < 2 || path.front() != '/' || path.back() == '/'
        || path.find('\0') != path.npos) {
        return false;
    }
    std::size_t begin = 1;
    while (begin < path.size()) {
        auto end = path.find('/', begin);
        if (end == path.npos) {
            end = path.size();
        }
        const auto component = path.substr(begin, end - begin);
        if (component.empty() || component == "." || component == "..") {
            return false;
        }
        begin = end + 1;
    }
    return true;
}

// 按字节上限读取资源文件，再校验UTF-8和NUL
std::string load_file(const std::string &path, std::uint64_t limit, const char *label) {
    auto read = io::read_file_limited(path, limit);
    if (!read) {
        const auto &error = read.error();
        reject(error.context == "io.bytes" ? "cppjieba.file_bytes" : "cppjieba.io",
            std::string(label) + ": " + error.message);
    }
    auto bytes = std::move(read).value();

    const auto invalid = utf8::find_invalid(bytes.begin(), bytes.end());
    if (invalid != bytes.end()) {
        reject("cppjieba.utf8",
            std::string(label) + ": invalid UTF-8 at byte "
                + std::to_string(invalid - bytes.begin()));
    }
    const auto nul = bytes.find('\0');
    if (nul != bytes.npos) {
        reject("cppjieba.nul", std::string(label) + ": NUL at byte " + std::to_string(nul));
    }
    return bytes;
}

// 去掉首尾ASCII空白
std::string_view trim_ascii(std::string_view text) {
    constexpr std::string_view space = " \t\r\n";
    const auto first = text.find_first_not_of(space);
    if (first == text.npos) {
        return {};
    }
    return text.substr(first, text.find_last_not_of(space) - first + 1);
}

// 按单个分隔符切分，keep_empty为false时跳过空段
std::vector<std::string_view> split(
    std::string_view text, char separator, bool keep_empty = false) {
    std::vector<std::string_view> parts;
    std::size_t begin = 0;
    while (begin <= text.size()) {
        auto end = text.find(separator, begin);
        if (end == text.npos) {
            end = text.size();
        }
        if (end != begin || keep_empty) {
            parts.push_back(text.substr(begin, end - begin));
        }
        if (end == text.size()) {
            break;
        }
        begin = end + 1;
    }
    return parts;
}

// 判断文本里是否含Unicode空白
bool contains_space(std::string_view text) {
    auto it = text.begin();
    while (it != text.end()) {
        if (base::is_white_space(utf8::next(it, text.end()))) {
            return true;
        }
    }
    return false;
}

// 解析词频：正整数且不超过INT_MAX
std::uint32_t frequency(std::string_view text, const char *context) {
    std::uint32_t value = 0;
    const auto r = std::from_chars(text.data(), text.data() + text.size(), value);
    if (r.ec != std::errc{} || r.ptr != text.data() + text.size() || value == 0
        || value > static_cast<std::uint32_t>(INT_MAX)) {
        reject(context, "frequency must be a positive decimal integer no greater than INT_MAX");
    }
    return value;
}

// 解析主词典或用户词典：每行"word [freq tag]"，词不得重复且为1到512个Unicode标量
std::vector<cppjieba::DictUnit> parse_dictionary(std::string_view text, bool user) {
    const char *context = user ? "cppjieba.user_dictionary" : "cppjieba.dictionary";
    std::vector<cppjieba::DictUnit> units;
    std::set<std::string_view> seen;
    std::size_t begin = 0;
    while (begin < text.size()) {
        auto end = text.find('\n', begin);
        if (end == text.npos) {
            end = text.size();
        }
        auto line = text.substr(begin, end - begin);
        if (!line.empty() && line.back() == '\r') {
            line.remove_suffix(1);
        }
        begin = end + 1;

        // 用户词典允许空行，主词典不允许
        if (user && line.empty()) {
            continue;
        }
        const auto parts = split(line, ' ');
        if ((!user && parts.size() != 3) || (user && (parts.empty() || parts.size() > 3))) {
            reject(context, "dictionary line has an unsupported field count");
        }
        for (const auto part : parts) {
            if (contains_space(part)) {
                reject(context, "dictionary fields cannot contain whitespace");
            }
        }
        if (!seen.insert(parts[0]).second) {
            reject(context, "dictionary contains a duplicate word");
        }

        cppjieba::DictUnit unit;
        if (!cppjieba::DecodeUTF8RunesInString(parts[0].data(), parts[0].size(), unit.word)
            || unit.word.empty() || unit.word.size() > 512) {
            reject(context, "dictionary word must contain 1 to 512 scalars");
        }
        unit.weight = parts.size() == 3 ? static_cast<double>(frequency(parts[1], context)) : 0.0;
        unit.tag = std::string(parts.size() >= 2 ? parts.back() : std::string_view{});
        units.push_back(std::move(unit));
    }
    if (!user && units.empty()) {
        reject(context, "main dictionary must not be empty");
    }
    return units;
}

// 解析一个HMM概率值：有限数且位于[-3.14e100, 0]
double probability(std::string_view text) {
    double value = 0;
    const auto r =
        std::from_chars(text.data(), text.data() + text.size(), value, std::chars_format::general);
    if (r.ec != std::errc{} || r.ptr != text.data() + text.size() || !std::isfinite(value)
        || value > 0.0 || value < -3.14e100) {
        reject("cppjieba.hmm_model", "probability must be a finite number in [-3.14e100,0]");
    }
    return value;
}

// 解析HMM模型：9行数据，前5行是4列概率，后4行是"标量:概率"发射表
std::unique_ptr<cppjieba::HMMModel> parse_model(std::string_view text) {
    // 1. 收集非空且不是注释的数据行
    std::vector<std::string_view> lines;
    for (std::size_t begin = 0; begin < text.size();) {
        auto end = text.find('\n', begin);
        if (end == text.npos) {
            end = text.size();
        }
        const auto line = trim_ascii(text.substr(begin, end - begin));
        begin = end + 1;
        if (!line.empty() && line.front() != '#') {
            lines.push_back(line);
        }
    }
    if (lines.size() != 9) {
        reject("cppjieba.hmm_model", "HMM requires exactly nine data lines");
    }

    // 2. 初始概率与转移概率
    auto model = std::make_unique<cppjieba::HMMModel>();
    for (std::size_t i = 0; i < 5; ++i) {
        const auto fields = split(lines[i], ' ');
        if (fields.size() != 4) {
            reject("cppjieba.hmm_model", "HMM probability rows require four fields");
        }
        for (std::size_t j = 0; j < 4; ++j) {
            if (i == 0) {
                model->startProb[j] = probability(fields[j]);
            } else {
                model->transProb[i - 1][j] = probability(fields[j]);
            }
        }
    }

    // 3. 四个发射概率表，每个键必须是唯一的单个Unicode标量
    for (std::size_t i = 0; i < 4; ++i) {
        auto &table = *model->emitProbVec[i];
        const auto entries = split(lines[i + 5], ',', true);
        if (entries.empty()) {
            reject("cppjieba.hmm_model", "HMM emission table must not be empty");
        }
        for (const auto entry : entries) {
            const auto colon = entry.find(':');
            if (colon == entry.npos || colon == 0 || colon + 1 == entry.size()
                || entry.find(':', colon + 1) != entry.npos) {
                reject(
                    "cppjieba.hmm_model", "HMM emission requires one scalar and one probability");
            }
            const auto key = entry.substr(0, colon);
            auto current = key.begin();
            const auto cp = utf8::next(current, key.end());
            if (current != key.end()
                || !table.emplace(cp, probability(entry.substr(colon + 1))).second) {
                reject("cppjieba.hmm_model", "HMM emission keys must be unique single scalars");
            }
        }
    }
    return model;
}

// 判断码点是否为ASCII字母或数字
bool ascii_word(std::uint32_t cp) noexcept {
    return (cp >= 'A' && cp <= 'Z') || (cp >= 'a' && cp <= 'z') || (cp >= '0' && cp <= '9');
}

// 判断码点是否为CJK汉字或〇（U+3007）
bool han(std::uint32_t cp) noexcept {
    return cp == 0x3007U || (cp >= 0x3400U && cp <= 0x4dbfU) || (cp >= 0x4e00U && cp <= 0x9fffU)
           || (cp >= 0xf900U && cp <= 0xfaffU) || (cp >= 0x20000U && cp <= 0x2a6dfU)
           || (cp >= 0x2a700U && cp <= 0x2b73fU) || (cp >= 0x2b740U && cp <= 0x2b81fU)
           || (cp >= 0x2b820U && cp <= 0x2ceafU) || (cp >= 0x2ceb0U && cp <= 0x2ebefU)
           || (cp >= 0x2ebf0U && cp <= 0x2ee5fU) || (cp >= 0x2f800U && cp <= 0x2fa1fU)
           || (cp >= 0x30000U && cp <= 0x3134fU) || (cp >= 0x31350U && cp <= 0x323afU);
}

base::Result<TokenSequence> failed(std::string context, std::string message) {
    return base::Result<TokenSequence>::failure({std::move(message), std::move(context)});
}

} // namespace

// 分词器内部实现，持有词典、HMM模型和MixSegment
struct CppJiebaTokenizer::Impl final {
    std::unique_ptr<cppjieba::DictTrie> dictionary;
    std::unique_ptr<cppjieba::HMMModel> model;
    std::unique_ptr<cppjieba::MixSegment> segment;
    bool use_hmm;
};

CppJiebaTokenizer::CppJiebaTokenizer(std::unique_ptr<Impl> implementation) noexcept
    : implementation_(std::move(implementation)) {}

CppJiebaTokenizer::~CppJiebaTokenizer() noexcept = default;

base::Result<std::unique_ptr<CppJiebaTokenizer>> CppJiebaTokenizer::create(CppJiebaConfig config) {
    using Result = base::Result<std::unique_ptr<CppJiebaTokenizer>>;

    // 1. 文件预算必须为正，所有路径必须是规范的绝对路径
    if (config.max_file_bytes == 0 || !valid_path(config.dictionary_path)
        || !valid_path(config.hmm_model_path)
        || (config.user_dictionary_path && !valid_path(*config.user_dictionary_path))) {
        return Result::failure(
            {"positive file budget and normalized absolute resource paths required",
                "cppjieba.config"});
    }

    try {
        // 2. 按上限读取并校验主词典
        const auto main_bytes =
            load_file(config.dictionary_path, config.max_file_bytes, "dictionary");
        auto main = parse_dictionary(main_bytes, false);

        // 3. 读取并校验HMM模型
        const auto model_bytes =
            load_file(config.hmm_model_path, config.max_file_bytes, "hmm_model");
        auto model = parse_model(model_bytes);

        // 4. 可选用户词典，空文件合法
        std::vector<cppjieba::DictUnit> user;
        if (config.user_dictionary_path) {
            const auto bytes =
                load_file(*config.user_dictionary_path, config.max_file_bytes, "user_dictionary");
            user = parse_dictionary(bytes, true);
        }

        // 5. 用已验证的内存数据构造分词器，构造过程中不再读文件
        auto impl = std::make_unique<Impl>();
        impl->dictionary = std::make_unique<cppjieba::DictTrie>(std::move(main), std::move(user));
        impl->model = std::move(model);
        impl->segment =
            std::make_unique<cppjieba::MixSegment>(impl->dictionary.get(), impl->model.get());
        impl->use_hmm = config.use_hmm;
        return Result::success(
            std::unique_ptr<CppJiebaTokenizer>(new CppJiebaTokenizer(std::move(impl))));
    } catch (InitFailure &failure) {
        return Result::failure(std::move(failure.error));
    }
}

base::Result<TokenSequence> CppJiebaTokenizer::tokenize(
    std::string_view input, const TokenizationLimits &limits) const {
    // 1. 四项预算必须为正，输入还要落在cppjieba的索引范围内
    if (limits.max_input_bytes == 0 || limits.max_tokens == 0 || limits.max_token_bytes == 0
        || limits.max_output_bytes == 0) {
        return failed("tokenizer.limits", "tokenization requires four positive limits");
    }
    const auto input_size = static_cast<std::uint64_t>(input.size());
    if (input_size > limits.max_input_bytes
        || input_size > static_cast<std::uint64_t>(INT_MAX / 4)) {
        return failed("tokenizer.input_bytes", "input exceeds byte budget or cppjieba index range");
    }

    // 2. UTF-8与NUL检查
    const auto invalid = utf8::find_invalid(input.begin(), input.end());
    if (invalid != input.end()) {
        return failed(
            "tokenizer.utf8", "invalid UTF-8 at byte " + std::to_string(invalid - input.begin()));
    }
    const auto nul = input.find('\0');
    if (nul != input.npos) {
        return failed("tokenizer.nul", "NUL at byte " + std::to_string(nul));
    }

    // 3. 先收集词段并检查三项预算，不构造输出
    std::vector<std::string_view> spans;
    std::uint64_t total = 0;
    const char *error = nullptr;
    const auto accept = [&](std::string_view word) {
        if (word.size() > limits.max_token_bytes) {
            error = "tokenizer.token_bytes";
            return false;
        }
        if (spans.size() == limits.max_tokens) {
            error = "tokenizer.tokens";
            return false;
        }
        if (word.size() > limits.max_output_bytes - total) {
            error = "tokenizer.output_bytes";
            return false;
        }
        total += word.size();
        spans.push_back(word);
        return true;
    };

    // 4. 汉字段交给cppjieba，要求结果连续、完整覆盖该段
    const auto cut_han = [&](std::string_view run) {
        cppjieba::RuneStrArray runes;
        if (!cppjieba::DecodeUTF8RunesInString(run.data(), run.size(), runes)) {
            throw std::runtime_error("cppjieba cannot decode validated run");
        }
        std::vector<cppjieba::WordRange> words;
        implementation_->segment->Cut(runes.begin(), runes.end(), words, implementation_->use_hmm);
        std::size_t offset = 0;
        for (const auto &word : words) {
            const auto begin = static_cast<std::size_t>(word.left->offset);
            const auto end = static_cast<std::size_t>(word.right->offset) + word.right->len;
            if (begin != offset || end <= begin || end > run.size()) {
                throw std::runtime_error("cppjieba violated contiguous word coverage");
            }
            offset = end;
            if (!accept(run.substr(begin, end - begin))) {
                return false;
            }
        }
        if (offset != run.size()) {
            throw std::runtime_error("cppjieba omitted validated run bytes");
        }
        return true;
    };

    // 5. 把文本切成"连续ASCII字母数字"和"连续汉字"两类段，其余字符作分隔丢弃
    auto current = input.begin();
    while (current != input.end()) {
        const auto start = current;
        const auto cp = utf8::next(current, input.end());
        const bool is_ascii = ascii_word(cp);
        const bool is_han = han(cp);
        if (!is_ascii && !is_han) {
            continue;
        }
        while (current != input.end()) {
            auto next = current;
            const auto point = utf8::next(next, input.end());
            if ((is_ascii && !ascii_word(point)) || (is_han && !han(point))) {
                break;
            }
            current = next;
        }
        const std::string_view run{start, static_cast<std::size_t>(current - start)};
        if (!(is_ascii ? accept(run) : cut_han(run))) {
            break;
        }
    }
    if (error) {
        return failed(error, "token sequence exceeds limit");
    }

    // 6. 从已校验的词段生成拥有型token
    TokenSequence output;
    output.reserve(spans.size());
    for (const auto word : spans) {
        output.emplace_back(word);
    }
    return base::Result<TokenSequence>::success(std::move(output));
}

} // namespace finch::text
