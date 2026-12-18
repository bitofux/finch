/*
 * PROJECT : FINCH
 * FILE    : normalize.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-16
 * BRIEF   : 文本规范化 
 */

#include <finch/text/normalize.hpp>

#include <string>
#include <utility>

#include <utf8.h>

#include <finch/base/unicode.hpp>

namespace finch::text {
namespace {

/*
 * 扫描已校验的输入，把规范化后的输出分段交给consume；consume返回false则提前结束。
 * 两遍扫描共用这一份逻辑：第一遍统计字节数，第二遍真正拼接。
 */
template <typename Consume>
bool visit_normalized(std::string_view input, Consume consume) {
    auto current = input.begin();
    bool started = false; // 是否已经输出过非空白字符
    bool pending = false; // 是否有一个等待输出的分隔空格

    while (current != input.end()) {
        const auto start = current;
        const auto point = utf8::next(current, input.end());

        // 空白只记录为待输出分隔符；开头的空白不记录，结尾的空白最终被丢弃
        if (base::is_white_space(point)) {
            pending = started;
            continue;
        }

        // 遇到下一个非空白字符时才真正输出分隔空格
        if (pending && !consume(std::string_view{" "})) {
            return false;
        }
        pending = false;

        // ASCII大写转小写，其余字符整段原样输出
        if (point >= 'A' && point <= 'Z') {
            const char lower = static_cast<char>(point + ('a' - 'A'));
            if (!consume(std::string_view{&lower, 1})) {
                return false;
            }
        } else if (!consume(std::string_view{start, static_cast<std::size_t>(current - start)})) {
            return false;
        }

        started = true;
    }

    return true;
}

base::Result<std::string> failure(std::string message, std::string context) {
    return base::Result<std::string>::failure({std::move(message), std::move(context)});
}

} // namespace

base::Result<std::string> normalize_utf8(
    std::string_view input, const NormalizationLimits &limits) {
    // 1. 预算必须为正
    if (limits.max_input_bytes == 0 || limits.max_output_bytes == 0) {
        return failure("normalization requires positive byte limits", "normalize.limits");
    }

    // 2. 输入大小
    if (static_cast<std::uint64_t>(input.size()) > limits.max_input_bytes) {
        return failure("normalization input exceeds byte limit", "normalize.input_bytes");
    }

    // 3. 严格UTF-8，报告第一个非法序列的字节偏移
    const auto invalid = utf8::find_invalid(input.begin(), input.end());
    if (invalid != input.end()) {
        return failure("invalid UTF-8 sequence at byte " + std::to_string(invalid - input.begin()),
            "normalize.utf8");
    }

    // 4. 拒绝NUL
    const auto nul = input.find('\0');
    if (nul != input.npos) {
        return failure("NUL at byte " + std::to_string(nul), "normalize.nul");
    }

    // 5. 第一遍：只计算输出字节数，超预算就不分配内存
    std::uint64_t size = 0;
    const bool fits = visit_normalized(input, [&](std::string_view part) {
        // 用减法比较，避免size + part.size()溢出
        if (part.size() > limits.max_output_bytes - size) {
            return false;
        }
        size += part.size();
        return true;
    });
    if (!fits) {
        return failure("normalized text exceeds output byte limit", "normalize.output_bytes");
    }

    // 6. 第二遍：按精确大小分配并拼接
    std::string output;
    output.reserve(static_cast<std::size_t>(size));
    static_cast<void>(visit_normalized(input, [&](std::string_view part) {
        output.append(part);
        return true;
    }));

    return base::Result<std::string>::success(std::move(output));
}
} // namespace finch::text
