/*
 * PROJECT : FINCH
 * FILE    : result.hpp
 * AUTHOR  : bitofux
 * DATE    : 2026-12-16
 * BRIEF   : 成功或失败的统一返回类型
 */

#ifndef RESULT_HPP
#define RESULT_HPP

#include <variant>
#include <string>
#include <type_traits>
#include <utility>

namespace finch::base {
/**
 * 失败分支持有的诊断信息
 */
struct Error final {
    std::string message; // 面向人的失败原因，可为空
    std::string context; // 稳定的失败标识，例如"normalize.utf8"，供调用方和测试比较
};

/*
 * 
 * 持有一个成功载荷，或一个失败Error
 */
template <typename T>
class [[nodiscard]] Result final {
    static_assert(
        std::is_object_v<T> && !std::is_array_v<T> && !std::is_const_v<T> && !std::is_volatile_v<T>,
        "Result<T> requires a non-cv, non-array object type");
    static_assert(std::is_move_constructible_v<T>, "Result<T> requires a move-constructible value");
    static_assert(
        std::is_nothrow_destructible_v<T>, "Result<T> requires a non-throwing destructor");

public:
    Result(const Result &) = default;
    Result(Result &&) = default;

    // 禁止赋值，避免在已返回的对象上替换成功或者失败分支
    Result &operator=(const Result &) = delete;
    Result &operator=(Result &&) = delete;

    // 创建持有成功载荷的结果
    static Result success(T value) {
        return Result(std::in_place_index<0>, std::move(value));
    }

    // 创建持有失败诊断的结果
    static Result failure(Error error) {
        return Result(std::in_place_index<1>, std::move(error));
    }

    // 判断当前是否持有成功载荷
    [[nodiscard]] bool has_value() const noexcept {
        return storage_.index() == 0;
    }

    // 让结果可以直接用于if条件
    explicit operator bool() const noexcept {
        return has_value();
    }

    // 取成功载荷；在失败分支上调用会抛出std::bad_variant_access
    T &value() & {
        return std::get<0>(storage_);
    }

    const T &value() const & {
        return std::get<0>(storage_);
    }

    // 右值结果直接移出载荷
    T value() && {
        return std::move(std::get<0>(storage_));
    }

    T value() const && {
        return std::get<0>(storage_);
    }

    // 取失败诊断；在成功分支上调用会抛出std::bad_variant_access
    Error &error() & {
        return std::get<1>(storage_);
    }

    const Error &error() const & {
        return std::get<1>(storage_);
    }

    Error error() && {
        return std::move(std::get<1>(storage_));
    }

    Error error() const && {
        return std::get<1>(storage_);
    }

private:
    Result(std::in_place_index_t<0>, T &&value)
        : storage_(std::in_place_index<0>, std::move(value)) {}

    Result(std::in_place_index_t<1>, Error &&error)
        : storage_(std::in_place_index<1>, std::move(error)) {}

    std::variant<T, Error> storage_; // 下标0是成功载荷，下标1是失败载荷
};

/**
 * 不携带成功载荷的特化，只表达成功或失败。
 */
template <>
class [[nodiscard]] Result<void> final {
public:
    Result(const Result &) = default;
    Result(Result &&) = default;
    Result &operator=(const Result &) = delete;
    Result &operator=(Result &&) = delete;

    static Result success() {
        return Result(std::in_place_index<0>);
    }

    static Result failure(Error error) {
        return Result(std::in_place_index<1>, std::move(error));
    }

    [[nodiscard]] bool has_value() const noexcept {
        return storage_.index() == 0;
    }

    explicit operator bool() const noexcept {
        return has_value();
    }

    // 成功时什么也不做；失败时抛出std::bad_variant_access
    void value() const {
        (void)std::get<0>(storage_);
    }

    Error &error() & {
        return std::get<1>(storage_);
    }

    const Error &error() const & {
        return std::get<1>(storage_);
    }

    Error error() && {
        return std::move(std::get<1>(storage_));
    }

    Error error() const && {
        return std::get<1>(storage_);
    }

private:
    explicit Result(std::in_place_index_t<0>) : storage_(std::in_place_index<0>) {}

    Result(std::in_place_index_t<1>, Error &&error)
        : storage_(std::in_place_index<1>, std::move(error)) {}

    std::variant<std::monostate, Error> storage_; // 下标0是无载荷成功，下标1是失败诊断
};
} // namespace finch::base

#endif // RESULT_HPP
