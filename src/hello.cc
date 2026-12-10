#include <finch/hello.hpp>

namespace finch {

std::string greet(const std::string& name) {
  return "hello, " + name;
}

}  // namespace finch
