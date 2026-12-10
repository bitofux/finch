#include <cstdlib>
#include <iostream>

#include <finch/hello.hpp>

#define CHECK(cond)                                                    \
  do {                                                                 \
    if (!(cond)) {                                                     \
      std::cerr << __FILE__ << ":" << __LINE__ << " FAILED: " #cond   \
                << std::endl;                                          \
      std::exit(1);                                                    \
    }                                                                  \
  } while (0)

int main() {
  CHECK(finch::greet("world") == "hello, world");
  std::cout << "ok\n";
  return 0;
}
