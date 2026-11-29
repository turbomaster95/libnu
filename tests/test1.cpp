#include <cstddef>
#include <nu.hpp>
#include <vector>

int main() {
  std::vector<std::byte> backing(1024*1024);

  nu::memory::Manager mgr(nu::memory::Slob, backing.data(), backing.size());
  nu::event::EventLoop loop(mgr);

  nu::python::Runtime ptn(mgr, loop);
  nu::lua::Runtime ltn(mgr, loop);

  ptn.run("print('Hello World!')");
  ltn.run("print('Hello, World!')");
}
