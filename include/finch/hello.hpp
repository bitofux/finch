#pragma once  // 防止头文件被重复包含

#include <string>

namespace finch {

// 声明:告诉编译器"有这样一个函数",实现在 src/hello.cc
std::string greet(const std::string& name);

}  // namespace finch
