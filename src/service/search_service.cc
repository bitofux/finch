/*
 * PROJECT : FINCH
 * FILE    : search_service.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-27
 * BRIEF   : 在线查询业务服务实现 
 */

#include <finch/service/search_service.hpp>

#include <filesystem>
#include <map>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>
#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <limits>
#include <string_view>

#include <finch/document/document_store.hpp>
#include <finch/index/inverted_index.hpp>
#include <finch/index/lexicon.hpp>
#include <finch/io/file_read.hpp>
#include <finch/snapshot/manifest.hpp>
#include <finch/text/cppjieba_tokenizer.hpp>
#include <finch/text/english_tokenizer.hpp>
#include <finch/text/stop_words.hpp>
#include <finch/query/highlight.hpp>
#include <finch/query/query.hpp>
#include <finch/query/recommendation.hpp>
#include <finch/query/summary.hpp>
#include <finch/query/top_k.hpp>
#include <finch/service/business_request.hpp>
#include <finch/text/normalize.hpp>
#include <utf8.h>

namespace finch::service {
namespace {

using base::Error;
using base::Result;
constexpr std::uint64_t mib = 1024U * 1024U;

// 启动时装载的分词管线，以及资源路径与 SHA（用于事后复核资源未变）
struct Pipeline final {
    struct Resource final {
        std::string path; // 规范化后的资源路径
        std::string sha;  // 装载时的 SHA-256
    };

    std::unique_ptr<text::TextPipeline> value; // 只读查询管线
    std::map<std::string, std::string> hashes; // 资源名到 SHA 或 absent
    std::vector<Resource> resources;           // 已装载资源，用于复核
};

// 配置校验：失败返回错误，成功返回空
std::optional<Error> validate_config(const SearchServiceConfig &config) {
    if (config.parent.empty()) {
        return Error{"快照父目录不能为空", "service.config"};
    }
    if (config.query_bytes == 0 || config.query_bytes > 65536 || config.max_k == 0
        || config.max_k > 100 || config.work == 0 || config.work > 50000000
        || config.output_bytes == 0 || config.output_bytes > protocol::frame_max_body_bytes
        || config.snapshot_bytes == 0 || config.snapshot_bytes > 512 * mib
        || config.resource_bytes == 0 || config.resource_bytes > 16 * mib) {
        return Error{"预算或上限越界", "service.config"};
    }
    if (config.tokenizer != "english" && config.tokenizer != "cppjieba") {
        return Error{"未知分词器", "service.config"};
    }
    if (config.tokenizer == "english"
        && (!config.dictionary.empty() || !config.model.empty() || !config.user.empty())) {
        return Error{"english 分词器不接受中文资源路径", "service.config"};
    }
    if (config.tokenizer == "cppjieba" && (config.dictionary.empty() || config.model.empty())) {
        return Error{"cppjieba 需要主词典和 HMM 模型", "service.config"};
    }
    return std::nullopt;
}

// 规范为绝对路径，拒绝 NUL 与 ".." 组件
Result<std::string> absolute_path(const std::string &raw) {
    using Output = Result<std::string>;
    if (raw.find('\0') != std::string::npos) {
        return Output::failure({"资源路径含 NUL", "service.path"});
    }
    const std::filesystem::path path(raw);
    for (const auto &part : path) {
        if (part == "..") {
            return Output::failure({"资源路径不能含 .. 组件", "service.path"});
        }
    }
    std::error_code error;
    const auto absolute = std::filesystem::absolute(path, error);
    if (error) {
        return Output::failure({"资源路径无法规范为绝对路径", "service.path"});
    }
    return Output::success(absolute.lexically_normal().string());
}

// 读取一个可选资源并登记 SHA；空路径登记为 absent，规范化路径写入 normalized_out
Result<std::string> load_resource(const std::string &name,
    const std::string &raw,
    std::uint64_t limit,
    Pipeline &pipeline,
    std::string *normalized_out = nullptr) {
    using Output = Result<std::string>;
    if (raw.empty()) {
        pipeline.hashes[name] = "absent";
        return Output::success(std::string{});
    }
    auto normalized = absolute_path(raw);
    if (!normalized) {
        return Output::failure(std::move(normalized).error());
    }
    const auto path = std::move(normalized).value();
    auto bytes = io::read_file_limited(path, limit);
    if (!bytes) {
        return Output::failure(std::move(bytes).error());
    }
    auto value = std::move(bytes).value();
    auto sha = snapshot::sha256_bytes(value);
    if (!sha) {
        return Output::failure(std::move(sha).error());
    }
    pipeline.hashes[name] = sha.value();
    pipeline.resources.push_back({path, sha.value()});
    if (normalized_out != nullptr) {
        *normalized_out = path;
    }
    return Output::success(std::move(value));
}

// 构造停用词集合、分词器和文本管线
Result<Pipeline> make_pipeline(const SearchServiceConfig &config) {
    using Output = Result<Pipeline>;
    Pipeline result;
    auto stop = load_resource("stopwords", config.stopwords, config.resource_bytes, result);
    if (!stop) {
        return Output::failure(std::move(stop).error());
    }
    std::vector<std::string_view> stop_sources;
    if (!config.stopwords.empty()) {
        stop_sources.push_back(stop.value());
    }
    auto words = text::StopWords::parse(stop_sources, {16 * mib, 1000000, 4096, 64 * mib});
    if (!words) {
        return Output::failure(std::move(words).error());
    }

    std::unique_ptr<text::Tokenizer> tokenizer;
    if (config.tokenizer == "english") {
        tokenizer = std::make_unique<text::EnglishTokenizer>();
    } else {
        std::string dict_path;
        std::string model_path;
        std::string user_path;
        auto dict = load_resource(
            "dictionary", config.dictionary, config.resource_bytes, result, &dict_path);
        if (!dict) {
            return Output::failure(std::move(dict).error());
        }
        auto model =
            load_resource("model", config.model, config.resource_bytes, result, &model_path);
        if (!model) {
            return Output::failure(std::move(model).error());
        }
        auto user = load_resource(
            "user_dictionary", config.user, config.resource_bytes, result, &user_path);
        if (!user) {
            return Output::failure(std::move(user).error());
        }
        text::CppJiebaConfig jieba;
        jieba.dictionary_path = dict_path;
        jieba.hmm_model_path = model_path;
        if (!config.user.empty()) {
            jieba.user_dictionary_path = user_path;
        }
        jieba.max_file_bytes = config.resource_bytes;
        jieba.use_hmm = config.hmm;
        auto created = text::CppJiebaTokenizer::create(std::move(jieba));
        if (!created) {
            return Output::failure(std::move(created).error());
        }
        tokenizer = std::move(created).value();
    }

    auto pipeline = text::TextPipeline::create(std::move(tokenizer), std::move(words).value());
    if (!pipeline) {
        return Output::failure(std::move(pipeline).error());
    }
    result.value = std::move(pipeline).value();
    return Output::success(std::move(result));
}

// 重新读取已登记资源并核对 SHA，防止初始化期间文件被替换
std::optional<Error> verify_pipeline_unchanged(const Pipeline &pipeline, std::uint64_t limit) {
    for (const auto &resource : pipeline.resources) {
        auto bytes = io::read_file_limited(resource.path, limit);
        if (!bytes) {
            return Error{
                "初始化期间资源不可读: " + bytes.error().message, "service.resource_changed"};
        }
        auto sha = snapshot::sha256_bytes(bytes.value());
        if (!sha || sha.value() != resource.sha) {
            return Error{"初始化期间资源发生变化", "service.resource_changed"};
        }
    }
    return std::nullopt;
}

// 由服务配置生成快照读取预算
snapshot::SnapshotReadLimits read_limits(const SearchServiceConfig &config) {
    const index::LexiconLimits lexicon{10000000, 512 * mib, 4096, 1000000, 64 * mib};
    return {{{16 * mib, 64 * mib}, 10000, config.snapshot_bytes, 1 * mib},
        {65536, config.snapshot_bytes, 2048 * mib},
        {lexicon, 10000, 1000000, 100000000, 10000},
        {lexicon, 10000, 100000000, 1000000, 10000000}};
}

const std::uint64_t kib = 1024U;

// 内部渲染失败，execute 捕获后映射为线上状态
struct Failure final {
    std::string context;          // 诊断标识
    std::string message;          // 面向人的说明
    protocol::ErrorStatus status; // 线上错误状态
};

// 按显式登记的业务诊断分类，未登记的保持 internal_error
protocol::ErrorStatus classify(std::string_view context) noexcept {
    constexpr std::string_view invalid[]{"query.empty",
        "query.mode",
        "query.top_k",
        "normalize.nul",
        "tokenizer.nul",
        "recommend.query",
        "recommend.nul",
        "recommend.top_k",
        "summary.options"};
    constexpr std::string_view resource[]{"normalize.input_bytes",
        "normalize.output_bytes",
        "tokenizer.input_bytes",
        "tokenizer.token_bytes",
        "tokenizer.tokens",
        "tokenizer.output_bytes",
        "frequency.input_bytes",
        "frequency.input_tokens",
        "frequency.token_bytes",
        "frequency.output_bytes",
        "frequency.output_tokens",
        "frequency.distinct_terms",
        "frequency.vocabulary_bytes",
        "candidate.terms",
        "candidate.postings",
        "candidate.documents",
        "ranking.work",
        "summary.content_bytes",
        "summary.query_terms",
        "summary.query_bytes",
        "summary.work",
        "highlight.text_bytes",
        "highlight.query_terms",
        "highlight.query_bytes",
        "highlight.work",
        "highlight.spans",
        "highlight.output_bytes",
        "recommend.query_bytes",
        "recommend.query_scalars",
        "recommend.character_links",
        "recommend.candidates",
        "recommend.candidate_bytes",
        "recommend.work",
        "recommend.output_bytes"};
    for (const auto name : invalid) {
        if (context == name) {
            return protocol::ErrorStatus::invalid_request;
        }
    }
    for (const auto name : resource) {
        if (context == name) {
            return protocol::ErrorStatus::resource_limit;
        }
    }
    return protocol::ErrorStatus::internal_error;
}

// 取出成功值；失败按 context 分类后抛出内部 Failure
template <class T>
T take(base::Result<T> value) {
    if (!value) {
        const auto &error = value.error();
        throw Failure{error.context, error.message, classify(error.context)};
    }
    return std::move(value).value();
}

// 计算 UTF-8 文本的 Unicode 标量数
std::uint64_t scalars(std::string_view bytes) {
    if (!utf8::is_valid(bytes.begin(), bytes.end())) {
        throw Failure{"service.display_utf8",
            "显示正文不是严格 UTF-8",
            protocol::ErrorStatus::internal_error};
    }
    return static_cast<std::uint64_t>(utf8::distance(bytes.begin(), bytes.end()));
}

// 受字节上限约束的 JSON 拼接器，超限或非法内容抛出内部 Failure
class JsonWriter final {
public:
    explicit JsonWriter(std::uint64_t limit) : limit_(limit) {}

    void raw(std::string_view value) {
        append(value);
    }

    void string(std::string_view value) {
        if (!utf8::is_valid(value.begin(), value.end())) {
            throw Failure{"service.output_utf8",
                "显示字段不是严格 UTF-8",
                protocol::ErrorStatus::internal_error};
        }
        constexpr char hex[] = "0123456789abcdef";
        append("\"");
        for (const char c : value) {
            const auto u = static_cast<unsigned char>(c);
            if (c == '"') {
                append("\\\"");
            } else if (c == '\\') {
                append("\\\\");
            } else if (u < 0x20) {
                const char escaped[6] = {'\\', 'u', '0', '0', hex[u >> 4U], hex[u & 15U]};
                append(std::string_view{escaped, 6});
            } else {
                append(std::string_view{&c, 1});
            }
        }
        append("\"");
    }

    void integer(std::uint64_t value) {
        append(std::to_string(value));
    }

    void boolean(bool value) {
        append(value ? "true" : "false");
    }

    void null() {
        append("null");
    }

    void score(double value) {
        if (!std::isfinite(value)) {
            throw Failure{"service.score", "排名分数无效", protocol::ErrorStatus::internal_error};
        }
        std::array<char, 32> buffer{};
        const auto result = std::to_chars(buffer.data(),
            buffer.data() + buffer.size(),
            value,
            std::chars_format::general,
            std::numeric_limits<double>::max_digits10);
        if (result.ec != std::errc{}) {
            throw Failure{"service.score", "分数序列化失败", protocol::ErrorStatus::internal_error};
        }
        append(
            std::string_view{buffer.data(), static_cast<std::size_t>(result.ptr - buffer.data())});
    }

    const std::string &bytes() const noexcept {
        return bytes_;
    }

private:
    void append(std::string_view value) {
        if (value.size() > limit_ - bytes_.size()) {
            throw Failure{"service.output_bytes",
                "完整 JSON 字节超限",
                protocol::ErrorStatus::resource_limit};
        }
        bytes_.append(value);
    }

    std::uint64_t limit_; // 字节上限
    std::string bytes_;   // 已写出的JSON
};

// 输出公共头部字段，字段与 CLI 保持一致
void write_header(
    JsonWriter &out, const BusinessRequest &request, const snapshot::Manifest &manifest) {
    const bool search = request.kind == RequestKind::search;
    const auto &provenance =
        search ? manifest.search_provenance : manifest.recommendation_provenance;
    out.raw("{\"schema_version\":1,\"command\":");
    out.string(search ? "SEARCH" : "SUGGEST");
    out.raw(",\"snapshot_version\":");
    out.string(std::to_string(manifest.snapshot.value()));
    out.raw(",\"build_version\":");
    out.string(manifest.build_version);
    out.raw(",\"input_sha256\":");
    out.string(provenance.input_sha256);
    out.raw(",\"config_sha256\":");
    out.string(provenance.config_sha256);
    out.raw(",\"top_k\":");
    out.integer(request.top_k);
}

// 渲染 SEARCH 响应
void render_search(JsonWriter &out,
    const BusinessRequest &request,
    const SearchServiceConfig &config,
    const snapshot::SnapshotReader &reader,
    const text::TextPipeline &pipeline) {
    const text::TextPipelineLimits text_limits{{config.query_bytes, config.query_bytes},
        {config.query_bytes, 65536, 4096, 4 * mib},
        {65536, 4 * mib, 4096, 65536, 4 * mib, 4096, 4 * mib}};
    const auto query = take(query::Query::from_text(
        request.text, pipeline, {request.mode, request.top_k}, {text_limits, config.max_k}));
    const auto ranked = take(query::rank_top_k(
        query, *reader.search(), {{{4096, 10000000, 10000}, config.work}, config.max_k}));

    // 短摘要不能隐藏完整正文扫描成本；所有返回正文先共同准入，再开始任何显示
    std::uint64_t query_scalars = 0;
    for (const auto &term : query.frequencies().terms) {
        query_scalars += scalars(term.first);
    }
    if (query_scalars == 0) {
        throw Failure{
            "service.display_work", "查询词标量数为零", protocol::ErrorStatus::internal_error};
    }
    std::uint64_t remaining = config.work;
    for (const auto &hit : ranked) {
        const auto *document = reader.document(hit.document_id);
        if (document == nullptr) {
            throw Failure{"service.document",
                "排名身份不属于同一快照",
                protocol::ErrorStatus::internal_error};
        }
        const auto count = scalars(document->content_);
        if (count > remaining / query_scalars) {
            throw Failure{"service.display_work",
                "全部返回正文匹配工作超限",
                protocol::ErrorStatus::resource_limit};
        }
        remaining -= count * query_scalars;
    }

    out.raw(",\"mode\":");
    out.string(request.mode == query::QueryMode::all ? "and" : "or");
    out.raw(",\"terms\":[");
    bool first = true;
    for (const auto &term : query.frequencies().terms) {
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
    for (const auto &hit : ranked) {
        const auto *document = reader.document(hit.document_id);
        const auto summary = take(query::make_summary(query,
            document->content_,
            {request.summary_window, request.summary_context},
            {16 * mib, 4096, 4 * mib, config.work, 4096}));
        const auto highlight = take(query::make_highlight(
            query, summary.text, {16384, 4096, 4 * mib, config.work, 16384, 256 * kib}));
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
        out.string(summary.text);
        out.raw(",\"source_byte_offset\":");
        out.integer(summary.source_byte_offset);
        out.raw(",\"matched\":");
        out.boolean(summary.matched);
        out.raw(",\"truncated_before\":");
        out.boolean(summary.truncated_before);
        out.raw(",\"truncated_after\":");
        out.boolean(summary.truncated_after);
        out.raw(",\"html\":");
        out.string(highlight.html);
        out.raw(",\"spans\":[");
        bool span_first = true;
        for (const auto &span : highlight.spans) {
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
    out.raw("]");
}

// 渲染 SUGGEST 响应
void render_suggest(JsonWriter &out,
    const BusinessRequest &request,
    const SearchServiceConfig &config,
    const snapshot::SnapshotReader &reader) {
    const auto cap = std::min<std::uint64_t>(4096, config.query_bytes);
    std::string key = request.text;
    if (request.normalize_key) {
        key = take(text::normalize_utf8(key, {cap, cap}));
    }
    const auto terms = take(query::recommend_terms(key,
        *reader.recommendation(),
        request.top_k,
        {cap, 4096, config.max_k, 10000000, 1000000, 64 * mib, config.work, 4 * mib}));
    out.raw(",\"key\":");
    out.string(key);
    out.raw(",\"normalized\":");
    out.boolean(request.normalize_key);
    out.raw(",\"results\":[");
    bool first = true;
    for (const auto &term : terms) {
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
    out.raw("]");
}

} // namespace

struct SearchService::Impl final {
    Impl(SearchServiceConfig selected, snapshot::SnapshotReader loaded, Pipeline resources)
        : config(std::move(selected)), reader(std::move(loaded)), pipeline(std::move(resources)) {}

    SearchServiceConfig config;      // 启动时固定的服务配置
    snapshot::SnapshotReader reader; // 拥有完整只读快照
    Pipeline pipeline;               // 固定分词资源与资源摘要
};

SearchService::SearchService(std::unique_ptr<Impl> state) noexcept : state_(std::move(state)) {}

SearchService::~SearchService() noexcept = default;

base::Result<std::unique_ptr<SearchService>> SearchService::create(SearchServiceConfig config) {
    using Output = base::Result<std::unique_ptr<SearchService>>;
    if (auto error = validate_config(config)) {
        return Output::failure(std::move(*error));
    }
    auto reader = snapshot::SnapshotReader::open(
        config.parent, base::SnapshotVersion{config.version}, read_limits(config));
    if (!reader) {
        return Output::failure(std::move(reader).error());
    }
    auto pipeline = make_pipeline(config);
    if (!pipeline) {
        return Output::failure(std::move(pipeline).error());
    }
    if (auto error = verify_pipeline_unchanged(pipeline.value(), config.resource_bytes)) {
        return Output::failure(std::move(*error));
    }
    auto state = std::make_unique<Impl>(
        std::move(config), std::move(reader).value(), std::move(pipeline).value());
    return Output::success(std::unique_ptr<SearchService>(new SearchService(std::move(state))));
}

SearchServiceResult SearchService::execute(const SearchTask &task) const {
    if (!task.valid()) {
        return protocol::ErrorStatus::invalid_request;
    }
    try {
        const auto parsed = parse_business_request(*task.request(), state_->config.max_k);
        if (!parsed) {
            return protocol::ErrorStatus::invalid_request;
        }
        const auto cap = std::min<std::uint64_t>(
            state_->config.output_bytes, static_cast<std::uint64_t>(task.body_limit()));
        JsonWriter out(cap);
        const auto &reader = state_->reader;
        write_header(out, *parsed, *reader.manifest());
        if (parsed->kind == RequestKind::search) {
            render_search(out, *parsed, state_->config, reader, *state_->pipeline.value);
        } else {
            render_suggest(out, *parsed, state_->config, reader);
        }
        out.raw("}");
        return out.bytes();
    } catch (const Failure &failure) {
        return failure.status;
    }
}

const snapshot::SnapshotReader &SearchService::snapshot() const noexcept {
    return state_->reader;
}

const text::TextPipeline &SearchService::pipeline() const noexcept {
    return *state_->pipeline.value;
}

std::uint64_t SearchService::index_version() const noexcept {
    return state_->reader.manifest()->snapshot.value();
}

const SearchServiceConfig &SearchService::config() const noexcept {
    return state_->config;
}

} // namespace finch::service
