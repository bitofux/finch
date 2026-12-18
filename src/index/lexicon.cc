/*
 * PROJECT : FINCH
 * FILE    : lexicon.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-18
 * BRIEF   : 词表与推荐词典
 */

#include <finch/index/lexicon.hpp>

#include <algorithm>
#include <cstdint>
#include <limits>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include <utf8.h>

#include <finch/base/unicode.hpp>

namespace finch::index {
namespace {

template <typename T>
base::Result<T> fail(std::string context, std::string message) {
    return base::Result<T>::failure({std::move(message), std::move(context)});
}

// 五项词表预算必须为正
bool valid_limits(const LexiconLimits &limits) noexcept {
    return limits.max_input_terms && limits.max_input_bytes && limits.max_term_bytes
           && limits.max_distinct_terms && limits.max_vocabulary_bytes;
}

// 校验词表输入：预算、输入条数与字节、UTF-8与NUL、词形；重复词也要校验
base::Result<void> validate_terms(
    const std::vector<std::string_view> &terms, const LexiconLimits &limits) {
    if (!valid_limits(limits)) {
        return fail<void>("lexicon.limits", "five positive limits required");
    }
    if (terms.size() > limits.max_input_terms) {
        return fail<void>("lexicon.input_terms", "too many input terms");
    }

    std::uint64_t bytes = 0;
    for (const auto word : terms) {
        if (word.size() > limits.max_term_bytes) {
            return fail<void>("lexicon.term_bytes", "term exceeds byte budget");
        }
        if (word.size() > limits.max_input_bytes - bytes) {
            return fail<void>("lexicon.input_bytes", "input bytes exceed budget");
        }
        bytes += word.size();
    }

    for (std::size_t index = 0; index < terms.size(); ++index) {
        const auto word = terms[index];
        const auto invalid = utf8::find_invalid(word.begin(), word.end());
        if (invalid != word.end()) {
            return base::Result<void>::failure(
                {"term " + std::to_string(index) + " invalid UTF-8 at byte "
                        + std::to_string(invalid - word.begin()),
                    "lexicon.utf8"});
        }
        const auto nul = word.find('\0');
        if (nul != word.npos) {
            return base::Result<void>::failure(
                {"term " + std::to_string(index) + " NUL at byte " + std::to_string(nul),
                    "lexicon.nul"});
        }
    }

    for (const auto word : terms) {
        if (word.empty()) {
            return fail<void>("lexicon.term", "term must be nonempty without whitespace");
        }
        auto cursor = word.begin();
        while (cursor != word.end()) {
            if (base::is_white_space(utf8::next(cursor, word.end()))) {
                return fail<void>("lexicon.term", "term must be nonempty without whitespace");
            }
        }
    }

    return base::Result<void>::success();
}

} // namespace

Lexicon::Lexicon(Lexicon &&other) noexcept : terms_(std::move(other.terms_)) {
    other.terms_.clear();
}

Lexicon &Lexicon::operator=(Lexicon &&other) noexcept {
    if (this != &other) {
        terms_ = std::move(other.terms_);
        other.terms_.clear();
    }
    return *this;
}

base::Result<Lexicon> Lexicon::build(
    const std::vector<std::string_view> &terms, const LexiconLimits &limits) {
    // 1. 校验全部输入
    auto valid = validate_terms(terms, limits);
    if (!valid) {
        return base::Result<Lexicon>::failure(std::move(valid).error());
    }

    // 2. 按UTF-8字节序排序并去重
    std::vector<std::string_view> sorted = terms;
    std::sort(sorted.begin(), sorted.end());
    sorted.erase(std::unique(sorted.begin(), sorted.end()), sorted.end());

    // 3. 检查唯一词条数与词表字节预算
    if (sorted.size() > limits.max_distinct_terms
        || sorted.size() > std::vector<std::string>{}.max_size()) {
        return fail<Lexicon>(
            "lexicon.distinct_terms", "unique term count exceeds budget or capacity");
    }
    std::uint64_t bytes = 0;
    for (const auto word : sorted) {
        if (word.size() > limits.max_vocabulary_bytes - bytes) {
            return fail<Lexicon>("lexicon.vocabulary_bytes", "vocabulary bytes exceed budget");
        }
        bytes += word.size();
    }

    // 4. 复制为拥有型词表
    std::vector<std::string> owned;
    owned.reserve(sorted.size());
    for (const auto word : sorted) {
        owned.emplace_back(word);
    }
    return base::Result<Lexicon>::success(Lexicon{std::move(owned)});
}

std::optional<base::TermId> Lexicon::find(std::string_view word) const {
    const auto it = std::lower_bound(
        terms_.begin(), terms_.end(), word, [](const std::string &candidate, std::string_view key) {
            return std::string_view{candidate} < key;
        });
    if (it == terms_.end() || std::string_view{*it} != word) {
        return std::nullopt;
    }
    return base::TermId{static_cast<std::uint64_t>(it - terms_.begin())};
}

std::optional<std::string_view> Lexicon::term(base::TermId id) const & noexcept {
    if (id.value() >= terms_.size()) {
        return std::nullopt;
    }
    return std::string_view{terms_[static_cast<std::size_t>(id.value())]};
}

RecommendationDictionary::RecommendationDictionary(Lexicon lexicon,
    std::vector<std::uint64_t> frequencies,
    CharacterIndex characters,
    std::uint64_t documents,
    std::uint64_t total_tokens) noexcept
    : lexicon_(std::move(lexicon)), frequencies_(std::move(frequencies)),
      characters_(std::move(characters)), documents_(documents), total_tokens_(total_tokens) {}

RecommendationDictionary::RecommendationDictionary(RecommendationDictionary &&other) noexcept
    : lexicon_(std::move(other.lexicon_)), frequencies_(std::move(other.frequencies_)),
      characters_(std::move(other.characters_)), documents_(std::exchange(other.documents_, 0)),
      total_tokens_(std::exchange(other.total_tokens_, 0)) {
    other.frequencies_.clear();
    other.characters_.clear();
}

RecommendationDictionary &RecommendationDictionary::operator=(
    RecommendationDictionary &&other) noexcept {
    if (this != &other) {
        lexicon_ = std::move(other.lexicon_);
        frequencies_ = std::move(other.frequencies_);
        characters_ = std::move(other.characters_);
        documents_ = std::exchange(other.documents_, 0);
        total_tokens_ = std::exchange(other.total_tokens_, 0);
        other.frequencies_.clear();
        other.characters_.clear();
    }
    return *this;
}

namespace {

// 校验累计表自洽并返回频次总和：每项为正、总和不溢出、等于total_tokens、不超过预算
base::Result<std::uint64_t> checked_total(
    const text::RecommendationFrequencies &input, const RecommendationDictionaryLimits &limits) {
    std::uint64_t total = 0;
    for (const auto &entry : input.terms) {
        if (!entry.second) {
            return fail<std::uint64_t>("dictionary.table", "frequencies must be positive");
        }
        if (entry.second > std::numeric_limits<std::uint64_t>::max() - total) {
            return fail<std::uint64_t>("dictionary.overflow", "total frequency overflows uint64");
        }
        total += entry.second;
    }
    if (total != input.total_tokens || (!input.documents && (!input.terms.empty() || total))) {
        return fail<std::uint64_t>("dictionary.table", "statistics do not match frequency table");
    }
    if (total > limits.max_total_tokens) {
        return fail<std::uint64_t>("dictionary.total_tokens", "total exceeds budget");
    }
    return base::Result<std::uint64_t>::success(total);
}

struct CharacterLinks {
    CharacterIndex characters;         // 字符到TermId列表的映射
    std::vector<std::uint64_t> counts; // 与词表同序的推荐累计次数
};

// 为每个词项建立字符到TermId列表的索引；词内重复字符只记一次
base::Result<CharacterLinks> build_character_index(const Lexicon &lexicon,
    const text::RecommendationFrequencies &input,
    const RecommendationDictionaryLimits &limits) {
    CharacterLinks out;
    out.counts.reserve(lexicon.terms().size());
    std::uint64_t links = 0;

    for (std::size_t index = 0; index < lexicon.terms().size(); ++index) {
        const auto &word = lexicon.terms()[index];
        out.counts.push_back(input.terms.at(word));

        // 一个词内先去重字符
        std::set<char32_t> unique;
        auto cursor = word.begin();
        while (cursor != word.end()) {
            unique.insert(static_cast<char32_t>(utf8::next(cursor, word.end())));
        }

        // 按TermId递增顺序把当前ID追加到每个字符的列表
        const auto id = base::TermId{static_cast<std::uint64_t>(index)};
        for (const auto cp : unique) {
            if (out.characters.find(cp) == out.characters.end()
                && out.characters.size() == limits.max_characters) {
                return fail<CharacterLinks>(
                    "dictionary.characters", "distinct characters exceed budget");
            }
            if (links == limits.max_character_links) {
                return fail<CharacterLinks>(
                    "dictionary.character_links", "character relations exceed budget");
            }
            out.characters[cp].push_back(id);
            ++links;
        }
    }
    return base::Result<CharacterLinks>::success(std::move(out));
}

} // namespace

base::Result<RecommendationDictionary> RecommendationDictionary::build(
    const text::RecommendationFrequencies &input, const RecommendationDictionaryLimits &limits) {
    // 1. 九项预算必须为正
    if (!valid_limits(limits.lexicon) || !limits.max_documents || !limits.max_total_tokens
        || !limits.max_characters || !limits.max_character_links) {
        return fail<RecommendationDictionary>("dictionary.limits", "nine positive limits required");
    }

    // 2. 检查交付次数与输入词条数
    if (input.documents > limits.max_documents) {
        return fail<RecommendationDictionary>("dictionary.documents", "too many deliveries");
    }
    if (input.terms.size() > limits.lexicon.max_input_terms) {
        return fail<RecommendationDictionary>("lexicon.input_terms", "too many input terms");
    }

    // 3. 校验全部词键
    std::vector<std::string_view> keys;
    keys.reserve(input.terms.size());
    for (const auto &entry : input.terms) {
        keys.push_back(entry.first);
    }
    auto valid = validate_terms(keys, limits.lexicon);
    if (!valid) {
        return base::Result<RecommendationDictionary>::failure(std::move(valid).error());
    }

    // 4. 校验累计表自洽
    auto total = checked_total(input, limits);
    if (!total) {
        return base::Result<RecommendationDictionary>::failure(std::move(total).error());
    }

    // 5. 构建推荐词表
    auto lexicon = Lexicon::build(keys, limits.lexicon);
    if (!lexicon) {
        return base::Result<RecommendationDictionary>::failure(std::move(lexicon).error());
    }

    // 6. 构建字符索引与对齐的频次数组
    auto links = build_character_index(lexicon.value(), input, limits);
    if (!links) {
        return base::Result<RecommendationDictionary>::failure(std::move(links).error());
    }

    return base::Result<RecommendationDictionary>::success(
        RecommendationDictionary(std::move(lexicon).value(),
            std::move(links.value().counts),
            std::move(links.value().characters),
            input.documents,
            total.value()));
}

std::optional<std::uint64_t> RecommendationDictionary::frequency(base::TermId id) const noexcept {
    if (id.value() >= frequencies_.size()) {
        return std::nullopt;
    }
    return frequencies_[static_cast<std::size_t>(id.value())];
}

} // namespace finch::index
