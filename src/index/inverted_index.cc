/*
 * PROJECT : FINCH
 * FILE    : inverted_index.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-24
 * BRIEF   : 倒排索引 
 */

#include <finch/index/inverted_index.hpp>

#include <algorithm>
#include <cstdint>
#include <limits>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace finch::index {
namespace {

using Output = base::Result<InvertedIndex>;

Output fail(std::string context, std::string message) {
    return Output::failure({std::move(message), std::move(context)});
}

// 九项预算必须全部为正
bool valid_limits(const InvertedIndexLimits &limits) noexcept {
    const auto &l = limits.lexicon;
    return l.max_input_terms && l.max_input_bytes && l.max_term_bytes && l.max_distinct_terms
           && l.max_vocabulary_bytes && limits.max_documents && limits.max_document_tokens
           && limits.max_total_tokens && limits.max_postings_per_term;
}

using DocumentPtrs = std::vector<const IndexDocument *>;

// 按DocumentId排序并拒绝重复
base::Result<DocumentPtrs> sorted_documents(
    const std::vector<IndexDocument> &input, const InvertedIndexLimits &limits) {
    if (input.size() > limits.max_documents) {
        return base::Result<DocumentPtrs>::failure({"too many documents", "index.documents"});
    }
    DocumentPtrs sorted;
    sorted.reserve(input.size());
    for (const auto &entry : input) {
        sorted.push_back(&entry);
    }
    std::sort(sorted.begin(), sorted.end(), [](const auto *a, const auto *b) {
        return a->document_id < b->document_id;
    });
    for (std::size_t i = 1; i < sorted.size(); ++i) {
        if (!(sorted[i - 1]->document_id < sorted[i]->document_id)) {
            return base::Result<DocumentPtrs>::failure({"duplicate document ID", "index.doc_id"});
        }
    }
    return base::Result<DocumentPtrs>::success(std::move(sorted));
}

struct Totals {
    CorpusStatistics statistics;               // 语料级统计
    std::vector<DocumentStatistics> documents; // 每篇文档统计
    std::vector<std::string_view> keys;        // 借用输入词键，用于构建搜索词表
};

// 校验一篇文档的TF：每项为正、总数与声明一致、单篇不超过预算；返回该篇总token数
base::Result<std::uint64_t> document_tokens(
    const finch::text::DocumentTermFrequencies &tf, const InvertedIndexLimits &limits) {
    std::uint64_t total = 0;
    for (const auto &term : tf.terms) {
        if (term.second == 0) {
            return base::Result<std::uint64_t>::failure(
                {"term frequency must be positive", "index.tf"});
        }
        if (term.second > std::numeric_limits<std::uint64_t>::max() - total) {
            return base::Result<std::uint64_t>::failure(
                {"term frequency sum overflows uint64", "index.overflow"});
        }
        total += term.second;
    }
    if (total != tf.total_tokens) {
        return base::Result<std::uint64_t>::failure(
            {"document total does not match frequencies", "index.tf"});
    }
    if (total > limits.max_document_tokens) {
        return base::Result<std::uint64_t>::failure(
            {"document token budget exceeded", "index.document_tokens"});
    }
    return base::Result<std::uint64_t>::success(total);
}

// 逐篇累计语料统计并收集全部词键，同时在复制前检查预算
base::Result<Totals> collect(const DocumentPtrs &sorted, const InvertedIndexLimits &limits) {
    Totals out;
    out.statistics.documents = static_cast<std::uint64_t>(sorted.size());
    out.documents.reserve(sorted.size());

    std::uint64_t input_bytes = 0;
    for (const auto *entry : sorted) {
        const auto &tf = entry->frequencies;

        // 1. 单篇TF校验
        auto total = document_tokens(tf, limits);
        if (!total) {
            return base::Result<Totals>::failure(std::move(total).error());
        }

        // 2. 全库TF总和与预算
        if (total.value()
            > std::numeric_limits<std::uint64_t>::max() - out.statistics.total_tokens) {
            return base::Result<Totals>::failure(
                {"total token sum overflows uint64", "index.overflow"});
        }
        const auto tokens = out.statistics.total_tokens + total.value();
        if (tokens > limits.max_total_tokens) {
            return base::Result<Totals>::failure(
                {"corpus token budget exceeded", "index.total_tokens"});
        }

        // 3. 关系数（Posting数）与词表输入条数预算
        const auto distinct = static_cast<std::uint64_t>(tf.terms.size());
        if (distinct > std::numeric_limits<std::uint64_t>::max() - out.statistics.total_postings) {
            return base::Result<Totals>::failure(
                {"total posting count overflows uint64", "index.overflow"});
        }
        const auto relations = out.statistics.total_postings + distinct;
        if (relations > limits.lexicon.max_input_terms) {
            return base::Result<Totals>::failure({"too many input terms", "lexicon.input_terms"});
        }

        out.statistics.total_tokens = tokens;
        out.statistics.total_postings = relations;
        out.documents.push_back({entry->document_id, total.value(), distinct});

        // 4. 收集词键并检查词键字节预算
        for (const auto &term : tf.terms) {
            if (term.first.size() > limits.lexicon.max_term_bytes) {
                return base::Result<Totals>::failure(
                    {"term exceeds byte budget", "lexicon.term_bytes"});
            }
            if (term.first.size() > limits.lexicon.max_input_bytes - input_bytes) {
                return base::Result<Totals>::failure(
                    {"input bytes exceed budget", "lexicon.input_bytes"});
            }
            input_bytes += term.first.size();
            out.keys.push_back(term.first);
        }
    }

    return base::Result<Totals>::success(std::move(out));
}

} // namespace

InvertedIndex::InvertedIndex(Lexicon lexicon,
    std::vector<PostingList> postings,
    std::vector<DocumentStatistics> documents,
    CorpusStatistics statistics) noexcept
    : lexicon_(std::move(lexicon)), postings_(std::move(postings)),
      documents_(std::move(documents)), statistics_(statistics) {}

InvertedIndex::InvertedIndex(InvertedIndex &&other) noexcept
    : lexicon_(std::move(other.lexicon_)), postings_(std::move(other.postings_)),
      documents_(std::move(other.documents_)), statistics_(other.statistics_) {
    other.postings_.clear();
    other.documents_.clear();
    other.statistics_ = {};
}

InvertedIndex &InvertedIndex::operator=(InvertedIndex &&other) noexcept {
    if (this != &other) {
        lexicon_ = std::move(other.lexicon_);
        postings_ = std::move(other.postings_);
        documents_ = std::move(other.documents_);
        statistics_ = other.statistics_;
        other.postings_.clear();
        other.documents_.clear();
        other.statistics_ = {};
    }
    return *this;
}

base::Result<InvertedIndex> InvertedIndex::build(
    const std::vector<IndexDocument> &input, const InvertedIndexLimits &limits) {
    // 1. 九项预算必须为正
    if (!valid_limits(limits)) {
        return fail("index.limits", "nine positive limits required");
    }

    // 2. 按DocumentId排序并拒绝重复
    auto sorted = sorted_documents(input, limits);
    if (!sorted) {
        return Output::failure(std::move(sorted).error());
    }

    // 3. 逐篇校验并累计统计
    auto totals = collect(sorted.value(), limits);
    if (!totals) {
        return Output::failure(std::move(totals).error());
    }

    // 4. 构建搜索词表
    auto lexicon = Lexicon::build(totals.value().keys, limits.lexicon);
    if (!lexicon) {
        return Output::failure(std::move(lexicon).error());
    }

    // 5. 按词表编号填充Posting列表；文档已按ID排序，列表自然严格递增
    std::vector<PostingList> postings(lexicon.value().terms().size());
    for (const auto *entry : sorted.value()) {
        for (const auto &term : entry->frequencies.terms) {
            const auto id = lexicon.value().find(term.first);
            if (!id) {
                return fail("index.term", "term missing from constructed vocabulary");
            }
            auto &list = postings[static_cast<std::size_t>(id->value())];
            if (list.size() >= limits.max_postings_per_term) {
                return fail("index.postings_per_term", "term document budget exceeded");
            }
            auto posting = Posting::from_count(entry->document_id, term.second);
            if (!posting) {
                return Output::failure(std::move(posting).error());
            }
            list.push_back(posting.value());
        }
    }

    auto &collected = totals.value();
    return Output::success(InvertedIndex{std::move(lexicon).value(),
        std::move(postings),
        std::move(collected.documents),
        collected.statistics});
}

const PostingList *InvertedIndex::postings(base::TermId term) const & noexcept {
    if (term.value() >= postings_.size()) {
        return nullptr;
    }
    return &postings_[static_cast<std::size_t>(term.value())];
}

const DocumentStatistics *InvertedIndex::document(base::DocumentId id) const & noexcept {
    const auto it = std::lower_bound(
        documents_.begin(), documents_.end(), id, [](const auto &entry, base::DocumentId key) {
            return entry.document_id < key;
        });
    return it != documents_.end() && it->document_id == id ? &*it : nullptr;
}

std::optional<std::uint64_t> InvertedIndex::document_frequency(base::TermId term) const noexcept {
    const auto *list = postings(term);
    if (!list) {
        return std::nullopt;
    }
    return static_cast<std::uint64_t>(list->size());
}

} // namespace finch::index
