/*
 * PROJECT : FINCH
 * FILE    : main.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-25
 * BRIEF   : finch-cli本地查询程序 
 */

#include "json_writer.hpp"
#include "network.hpp"
#include "options.hpp"

#include <cstdint>
#include <iostream>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <finch/base/snapshot_version.hpp>
#include <finch/document/document.hpp>
#include <finch/index/weighted_index.hpp>
#include <finch/io/file_read.hpp>
#include <finch/query/highlight.hpp>
#include <finch/query/query.hpp>
#include <finch/query/ranking.hpp>
#include <finch/query/recommendation.hpp>
#include <finch/query/summary.hpp>
#include <finch/query/top_k.hpp>
#include <finch/snapshot/reader.hpp>
#include <finch/text/cppjieba_tokenizer.hpp>
#include <finch/text/english_tokenizer.hpp>
#include <finch/text/normalize.hpp>
#include <finch/text/stop_words.hpp>
#include <finch/text/text_pipeline.hpp>

namespace {

using namespace finch;

constexpr std::uint64_t max_work = 50000000;
constexpr std::uint64_t max_output = 16ULL << 20;
constexpr std::uint64_t max_snapshot = 512ULL << 20;

// 构造文本管线，与 indexer 使用同一套规则
std::unique_ptr<text::TextPipeline> make_pipeline(const cli::Options &options) {
    // 1. 停用词
    std::vector<std::string> stop_bytes;
    for (const auto &path : options.stopwords) {
        auto bytes = io::read_file_limited(path, 16ULL << 20);
        if (!bytes) {
            throw std::runtime_error("stopwords " + path + ": " + bytes.error().message);
        }
        stop_bytes.push_back(std::move(bytes).value());
    }
    std::vector<std::string_view> stop_sources;
    stop_sources.reserve(stop_bytes.size());
    for (const auto &bytes : stop_bytes) {
        stop_sources.push_back(bytes);
    }
    auto stops = text::StopWords::parse(stop_sources, {16ULL << 20, 1000000, 4096, 64ULL << 20});
    if (!stops) {
        throw std::runtime_error("stopwords: " + stops.error().message);
    }

    // 2. 分词器
    std::unique_ptr<text::Tokenizer> tokenizer;
    if (options.tokenizer == "english") {
        tokenizer = std::make_unique<text::EnglishTokenizer>();
    } else {
        auto created = text::CppJiebaTokenizer::create({options.dictionary,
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

    auto pipeline = text::TextPipeline::create(std::move(tokenizer), std::move(stops).value());
    if (!pipeline) {
        throw std::runtime_error("text pipeline: " + pipeline.error().message);
    }
    return std::move(pipeline).value();
}

// 输出公共头部字段
void write_header(cli::JsonWriter &out,
    const cli::Options &options,
    const snapshot::Manifest &manifest,
    bool search_command) {
    const auto &provenance =
        search_command ? manifest.search_provenance : manifest.recommendation_provenance;
    out.raw("{\"schema_version\":1,\"command\":");
    out.string(options.command);
    out.raw(",\"snapshot_version\":");
    out.string(std::to_string(manifest.snapshot.value()));
    out.raw(",\"build_version\":");
    out.string(manifest.build_version);
    out.raw(",\"input_sha256\":");
    out.string(provenance.input_sha256);
    out.raw(",\"config_sha256\":");
    out.string(provenance.config_sha256);
    out.raw(",\"top_k\":");
    out.integer(options.top_k);
}

int run_search(const cli::Options &options, const snapshot::SnapshotReader &reader) {
    // 1. 构造查询
    auto pipeline = make_pipeline(options);
    const text::TextPipelineLimits text_limits{{1 << 20, 1 << 20},
        {1 << 20, 100000, 1 << 16, 1 << 24},
        {100000, 1 << 24, 1 << 16, 100000, 1 << 24, 100000, 1 << 24}};
    auto query = query::Query::from_text(
        options.input, *pipeline, {options.mode, options.top_k}, {text_limits, 100});
    if (!query) {
        std::cerr << "query error: " << query.error().context << " " << query.error().message
                  << '\n';
        return 1;
    }

    // 2. 候选召回、排序、top-k
    const query::TopKLimits top_limits{{{4096, 10000000, 10000}, max_work}, 100};
    auto ranked = query::rank_top_k(query.value(), *reader.search(), top_limits);
    if (!ranked) {
        std::cerr << "rank error: " << ranked.error().context << " " << ranked.error().message
                  << '\n';
        return 1;
    }

    // 3. 组装 JSON
    cli::JsonWriter out(max_output);
    write_header(out, options, *reader.manifest(), true);
    out.raw(",\"mode\":");
    out.string(options.mode == query::QueryMode::all ? "and" : "or");
    out.raw(",\"terms\":[");
    bool first = true;
    for (const auto &term : query.value().frequencies().terms) {
        if (!first) {
            out.raw(",");
        }
        first = false;
        out.raw("{\"term\":");
        out.string(term.first);
        out.raw(",\"tf\":");
        out.integer(term.second);
        out.raw("}");
    }
    out.raw("],\"results\":[");

    first = true;
    for (const auto &hit : ranked.value()) {
        const auto *document = reader.document(hit.document_id);
        if (document == nullptr) {
            std::cerr << "ranked document missing from snapshot: " << hit.document_id.value()
                      << '\n';
            return 1;
        }

        const query::SummaryOptions summary_options{
            options.summary_window, options.summary_context};
        const query::SummaryLimits summary_limits{16ULL << 20, 1000, 4ULL << 20, max_work, 4096};
        auto summary =
            query::make_summary(query.value(), document->content_, summary_options, summary_limits);
        if (!summary) {
            std::cerr << "summary error: " << summary.error().context << " "
                      << summary.error().message << '\n';
            return 1;
        }

        const query::HighlightLimits highlight_limits{
            16384, 1000, 4ULL << 20, max_work, 4096, 1 << 20};
        auto highlight =
            query::make_highlight(query.value(), summary.value().text, highlight_limits);
        if (!highlight) {
            std::cerr << "highlight error: " << highlight.error().context << " "
                      << highlight.error().message << '\n';
            return 1;
        }

        if (!first) {
            out.raw(",");
        }
        first = false;
        out.raw("{\"document_id\":");
        out.string(std::to_string(hit.document_id.value()));
        out.raw(",\"score\":");
        out.score(hit.score);
        out.raw(",\"title\":");
        out.string(document->title_);
        out.raw(",\"url\":");
        if (document->url_) {
            out.string(*document->url_);
        } else {
            out.null();
        }
        out.raw(",\"summary\":{\"text\":");
        out.string(summary.value().text);
        out.raw(",\"source_byte_offset\":");
        out.integer(summary.value().source_byte_offset);
        out.raw(",\"matched\":");
        out.boolean(summary.value().matched);
        out.raw(",\"truncated_before\":");
        out.boolean(summary.value().truncated_before);
        out.raw(",\"truncated_after\":");
        out.boolean(summary.value().truncated_after);
        out.raw(",\"html\":");
        out.string(highlight.value().html);
        out.raw(",\"spans\":[");
        bool span_first = true;
        for (const auto &span : highlight.value().spans) {
            if (!span_first) {
                out.raw(",");
            }
            span_first = false;
            out.raw("{\"byte_offset\":");
            out.integer(span.byte_offset);
            out.raw(",\"byte_length\":");
            out.integer(span.byte_length);
            out.raw("}");
        }
        out.raw("]}}");
    }
    out.raw("]}\n");

    if (!out.ok()) {
        std::cerr << "output error: JSON output exceeds byte budget" << '\n';
        return 1;
    }
    std::cout << out.bytes();
    return std::cout ? 0 : 1;
}

int run_suggest(const cli::Options &options, const snapshot::SnapshotReader &reader) {
    // 1. 词键，可选规范化
    std::string key = options.input;
    if (options.normalize_key) {
        auto normalized = text::normalize_utf8(key, {4096, 4096});
        if (!normalized) {
            std::cerr << "key normalize error: " << normalized.error().context << " "
                      << normalized.error().message << '\n';
            return 1;
        }
        key = std::move(normalized).value();
    }

    // 2. 推荐查询
    const query::RecommendationLimits recommendation_limits{
        4096, 4096, 100, max_work, 1000000, 64ULL << 20, max_work, 4ULL << 20};
    auto terms =
        query::recommend_terms(key, *reader.recommendation(), options.top_k, recommendation_limits);
    if (!terms) {
        std::cerr << "suggest error: " << terms.error().context << " " << terms.error().message
                  << '\n';
        return 1;
    }

    // 3. 组装 JSON
    cli::JsonWriter out(max_output);
    write_header(out, options, *reader.manifest(), false);
    out.raw(",\"key\":");
    out.string(key);
    out.raw(",\"normalized\":");
    out.boolean(options.normalize_key);
    out.raw(",\"results\":[");
    bool first = true;
    for (const auto &term : terms.value()) {
        if (!first) {
            out.raw(",");
        }
        first = false;
        out.raw("{\"term_id\":");
        out.string(std::to_string(term.term_id.value()));
        out.raw(",\"term\":");
        out.string(term.term);
        out.raw(",\"distance\":");
        out.integer(term.distance);
        out.raw(",\"frequency\":");
        out.integer(term.frequency);
        out.raw("}");
    }
    out.raw("]}\n");

    if (!out.ok()) {
        std::cerr << "output error: JSON output exceeds byte budget" << '\n';
        return 1;
    }
    std::cout << out.bytes();
    return std::cout ? 0 : 1;
}

} // namespace

int main(int argc, char **argv) {
    if (argc >= 2 && std::string_view(argv[1]) == "--network") {
        return cli::network_main(argc, argv);
    }
    if (argc == 2 && std::string_view(argv[1]) == "--help") {
        std::cout << cli::usage() << cli::network_help();
        std::cout.flush();
        return std::cout ? 0 : 3;
    }

    auto parsed = cli::parse_arguments(argc, argv);
    if (!parsed.ok) {
        std::cerr << parsed.error << '\n' << cli::usage();
        return 2;
    }
    if (parsed.help) {
        std::cout << cli::usage();
        return 0;
    }

    try {
        // 构造足够大的读取预算
        const snapshot::SnapshotReadLimits limits{
            {{1 << 24, 64ULL << 20}, 100000, 1024ULL << 20, 16ULL << 20},
            {1 << 16, 512ULL << 20, 2048ULL << 20},
            {{10000000, 512ULL << 20, 1 << 16, 1000000, 128ULL << 20},
                100000,
                10000000,
                100000000,
                100000},
            {{10000000, 512ULL << 20, 1 << 16, 1000000, 128ULL << 20},
                100000,
                100000000,
                1000000,
                10000000}};
        auto reader = snapshot::SnapshotReader::open(
            parsed.options.snapshot, base::SnapshotVersion{parsed.options.version}, limits);
        if (!reader) {
            std::cerr << "snapshot error: " << reader.error().context << " "
                      << reader.error().message << '\n';
            return 1;
        }
        if (parsed.options.command == "SEARCH") {
            return run_search(parsed.options, reader.value());
        }
        return run_suggest(parsed.options, reader.value());
    } catch (const std::exception &e) {
        std::cerr << "error: " << e.what() << '\n';
        return 1;
    }
}
