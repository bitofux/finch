/*
 * PROJECT : FINCH
 * FILE    : main.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-25
 * BRIEF   : finch-index离线建库程序 
 */
#include "options.hpp"

#include <cstdint>
#include <filesystem>
#include <iostream>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <finch/base/snapshot_version.hpp>
#include <finch/document/corpus.hpp>
#include <finch/document/document_url.hpp>
#include <finch/document/duplicate_decision.hpp>
#include <finch/document/simhash.hpp>
#include <finch/index/inverted_index.hpp>
#include <finch/index/lexicon.hpp>
#include <finch/index/weighted_index.hpp>
#include <finch/io/file_read.hpp>
#include <finch/snapshot/manifest.hpp>
#include <finch/snapshot/writer.hpp>
#include <finch/text/cppjieba_tokenizer.hpp>
#include <finch/text/english_tokenizer.hpp>
#include <finch/text/stop_words.hpp>
#include <finch/text/term_frequency.hpp>
#include <finch/text/text_pipeline.hpp>

namespace {

using namespace finch;
using namespace finch::document;
using namespace finch::text;
using namespace finch::index;

constexpr std::uint64_t max_records = 100000;

const TextPipelineLimits text_limits{{32ULL << 20, 32ULL << 20},
    {32ULL << 20, 10000000, 1 << 16, 128ULL << 20},
    {10000000, 128ULL << 20, 1 << 16, 10000000, 128ULL << 20, 10000000, 128ULL << 20}};

const LexiconLimits lexicon_limits{10000000, 512ULL << 20, 1 << 16, 1000000, 128ULL << 20};
const InvertedIndexLimits index_limits{
    lexicon_limits, max_records, 10000000, 100000000, max_records};
const RecommendationDictionaryLimits dictionary_limits{
    lexicon_limits, max_records, 100000000, 1000000, 10000000};
const snapshot::SnapshotWriteLimits write_limits{
    {{1 << 24, 64ULL << 20}, max_records, 1024ULL << 20, 16ULL << 20},
    {1 << 16, 512ULL << 20, 2048ULL << 20}};

std::string load_file(const std::string &path, std::uint64_t limit) {
    auto bytes = io::read_file_limited(path, limit);
    if (!bytes) {
        throw std::runtime_error(path + ": " + bytes.error().message);
    }
    return std::move(bytes).value();
}

std::string sha256_of(std::string_view bytes) {
    auto hash = snapshot::sha256_bytes(bytes);
    if (!hash) {
        throw std::runtime_error(hash.error().message);
    }
    return std::move(hash).value();
}

std::string hex(std::string_view bytes) {
    constexpr char digits[] = "0123456789abcdef";
    std::string out;
    out.reserve(bytes.size() * 2);
    for (const unsigned char c : bytes) {
        out.push_back(digits[c >> 4U]);
        out.push_back(digits[c & 15U]);
    }
    return out;
}

// 构造文本管线，同时把影响输出的配置写入 config_description
std::unique_ptr<TextPipeline> make_pipeline(
    const indexer::Options &options, std::string &config_description) {
    // 1. 停用词
    std::vector<std::string> stop_bytes;
    for (const auto &path : options.stopwords) {
        auto bytes = load_file(path, 16ULL << 20);
        config_description += "stopwords " + sha256_of(bytes) + "\n";
        stop_bytes.push_back(std::move(bytes));
    }
    std::vector<std::string_view> stop_sources;
    stop_sources.reserve(stop_bytes.size());
    for (const auto &bytes : stop_bytes) {
        stop_sources.push_back(bytes);
    }
    auto stops = StopWords::parse(stop_sources, {16ULL << 20, 1000000, 4096, 64ULL << 20});
    if (!stops) {
        throw std::runtime_error("stopwords: " + stops.error().message);
    }

    // 2. 分词器
    config_description += "tokenizer " + options.tokenizer + "\n";
    std::unique_ptr<Tokenizer> tokenizer;
    if (options.tokenizer == "english") {
        tokenizer = std::make_unique<EnglishTokenizer>();
    } else {
        config_description +=
            "dictionary " + sha256_of(load_file(options.dictionary, 16ULL << 20)) + "\n";
        config_description += "model " + sha256_of(load_file(options.model, 16ULL << 20)) + "\n";
        if (!options.user_dictionary.empty()) {
            config_description += "user_dictionary "
                                  + sha256_of(load_file(options.user_dictionary, 16ULL << 20))
                                  + "\n";
        }
        config_description += std::string("hmm ") + (options.hmm ? "on" : "off") + "\n";
        auto created = CppJiebaTokenizer::create({options.dictionary,
            options.model,
            options.user_dictionary.empty() ? std::nullopt
                                            : std::optional<std::string>{options.user_dictionary},
            16ULL << 20,
            options.hmm});
        if (!created) {
            throw std::runtime_error("cppjieba: " + created.error().message);
        }
        tokenizer = std::move(created).value();
    }

    // 3. 管线
    auto pipeline = TextPipeline::create(std::move(tokenizer), std::move(stops).value());
    if (!pipeline) {
        throw std::runtime_error("text pipeline: " + pipeline.error().message);
    }
    return std::move(pipeline).value();
}

// 一篇已分析文档：文档本身与单文档 TF
struct Analyzed final {
    Document document;                   // 文档
    DocumentTermFrequencies frequencies; // 单文档词频
};

// SimHash 去重：返回 kept 文档，以及从全部已分析文档中剔除重复/无特征后的结果
std::vector<Analyzed> deduplicate(
    const std::vector<Analyzed> &all, std::uint32_t distance, DuplicateCounts &counts) {
    // 1. 生成指纹与候选
    std::vector<DuplicateCandidate> candidates;
    candidates.reserve(all.size());
    for (const auto &item : all) {
        auto fingerprint = make_simhash(item.frequencies, {1000000, 4096, 64ULL << 20, 1000000});
        if (!fingerprint) {
            throw std::runtime_error("simhash: " + fingerprint.error().message);
        }
        candidates.push_back({item.document.id_, item.document.source_, fingerprint.value()});
    }

    // 2. 决策
    auto report =
        decide_duplicates(candidates, {distance}, {max_records, 4096, 64ULL << 20, 100000000});
    if (!report) {
        throw std::runtime_error("dedup: " + report.error().message);
    }
    counts = report.value().counts;

    // 3. 收集 kept 文档
    std::vector<Analyzed> kept;
    for (const auto &decision : report.value().decisions) {
        if (decision.disposition != DuplicateDisposition::kept) {
            continue;
        }
        for (const auto &item : all) {
            if (item.document.id_ == decision.doc_id) {
                kept.push_back(item);
                break;
            }
        }
    }
    return kept;
}

int run(const indexer::Options &options) {
    // 1. 扫描语料
    auto corpus = scan_corpus(options.input);
    if (!corpus.errors.empty()) {
        for (const auto &error : corpus.errors) {
            std::cerr << "scan error: " << error << '\n';
        }
        return 1;
    }

    // 1.1 统一生成文档链接：覆盖 TXT 的空链接与 HTML 页面自带的 canonical
    for (auto &doc : corpus.documents) {
        doc.url_ = make_document_url(options.base_url, doc.source_);
    }

    // 2. 输入摘要与配置摘要
    std::string config_description = "FINCH-INDEXER-CONFIG 1\n";
    config_description += "dedup_distance " + std::to_string(options.dedup_distance) + "\n";
    // 取规范化后的前缀，带不带结尾 '/' 等价；换前缀即配置不相容
    config_description += "base_url " + make_document_url(options.base_url, "") + "\n";
    auto pipeline = make_pipeline(options, config_description);
    const auto config_sha = sha256_of(config_description);

    std::string input_description = "FINCH-INDEXER-INPUTS 1\n";
    std::vector<Analyzed> analyzed_all;
    std::vector<Analyzed> analyzed_kept;
    DuplicateCounts counts;
    // std::uint64_t total_tokens = 0;

    // 3. 逐篇分析
    for (const auto &doc : corpus.documents) {
        auto analysis = pipeline->analyze(doc.content_, text_limits);
        if (!analysis) {
            std::cerr << "analyze failed: " << doc.source_ << ": " << analysis.error().context
                      << " " << analysis.error().message << '\n';
            return 1;
        }
        input_description += "F " + hex(doc.source_) + " " + std::to_string(doc.content_.size())
                             + " " + sha256_of(doc.content_) + "\n";
        // total_tokens += analysis.value().tf.total_tokens;
        analyzed_all.push_back({doc, analysis.value().tf});
    }

    // 4. 去重
    analyzed_kept = deduplicate(analyzed_all, options.dedup_distance, counts);

    // 5. 搜索分支：只保留 kept 文档
    std::vector<IndexDocument> index_input;
    index_input.reserve(analyzed_kept.size());
    std::vector<Document> kept_documents;
    kept_documents.reserve(analyzed_kept.size());
    for (const auto &item : analyzed_kept) {
        index_input.push_back({item.document.id_, item.frequencies});
        kept_documents.push_back(item.document);
    }
    auto raw = InvertedIndex::build(index_input, index_limits);
    if (!raw) {
        std::cerr << "inverted index failed: " << raw.error().context << " " << raw.error().message
                  << '\n';
        return 1;
    }
    auto weighted = WeightedIndex::build(std::move(raw).value(), {max_records, 1000000, 100000000});
    if (!weighted) {
        std::cerr << "weighted index failed: " << weighted.error().context << " "
                  << weighted.error().message << '\n';
        return 1;
    }

    // 6. 推荐分支：全部成功分析的文档（不去重）
    std::vector<DocumentTermFrequencies> all_tf;
    all_tf.reserve(analyzed_all.size());
    for (const auto &item : analyzed_all) {
        all_tf.push_back(item.frequencies);
    }
    auto accumulated = accumulate_recommendation_batch(
        all_tf, {max_records, 1000000, 4096, 64ULL << 20, 100000000});
    if (!accumulated) {
        std::cerr << "recommendation accumulate failed: " << accumulated.error().context << " "
                  << accumulated.error().message << '\n';
        return 1;
    }
    auto dictionary = RecommendationDictionary::build(accumulated.value(), dictionary_limits);
    if (!dictionary) {
        std::cerr << "recommendation dictionary failed: " << dictionary.error().context << " "
                  << dictionary.error().message << '\n';
        return 1;
    }

    // 7. 写出并发布快照
    snapshot::SnapshotMetadata metadata{base::SnapshotVersion{options.version},
        options.build_version,
        {sha256_of(input_description), config_sha},
        {sha256_of(input_description), config_sha}};
    auto published = snapshot::write_snapshot(options.output,
        kept_documents,
        weighted.value(),
        dictionary.value(),
        metadata,
        write_limits);
    if (!published) {
        std::cerr << "write snapshot failed: " << published.error().context << " "
                  << published.error().message << '\n';
        return 1;
    }

    // 8. 打印报告
    const auto &stats = weighted.value().raw_index().statistics();
    std::cout << "snapshot=" << options.version << '\n'
              << "documents.scanned=" << corpus.documents.size() << '\n'
              << "documents.kept=" << counts.kept << '\n'
              << "documents.duplicates=" << counts.duplicates << '\n'
              << "documents.no_features=" << counts.no_features << '\n'
              << "documents.comparisons=" << counts.comparisons << '\n'
              << "search.documents=" << stats.documents << '\n'
              << "search.terms=" << weighted.value().raw_index().lexicon().terms().size() << '\n'
              << "search.total_tokens=" << stats.total_tokens << '\n'
              << "search.postings=" << stats.total_postings << '\n'
              << "recommendation.documents=" << dictionary.value().documents() << '\n'
              << "recommendation.terms=" << dictionary.value().lexicon().terms().size() << '\n'
              << "recommendation.total_tokens=" << dictionary.value().total_tokens() << '\n'
              << "durability="
              << (published.value().durability == snapshot::PublicationDurability::synced
                         ? "synced"
                         : "unconfirmed")
              << '\n';
    return published.value().durability == snapshot::PublicationDurability::synced ? 0 : 3;
}

} // namespace

int main(int argc, char **argv) {
    auto parsed = finch::indexer::parse_arguments(argc, argv);
    if (!parsed.ok) {
        std::cerr << parsed.error << '\n' << finch::indexer::usage();
        return 2;
    }
    if (parsed.help) {
        std::cout << finch::indexer::usage();
        return 0;
    }
    try {
        return run(parsed.options);
    } catch (const std::exception &e) {
        std::cerr << "error: " << e.what() << '\n';
        return 1;
    }
}
