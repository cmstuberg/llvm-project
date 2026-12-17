// C++ smoke test for clang on Mac OS X 10.5 PowerPC with GCC 15's libstdc++.
#include <algorithm>
#include <atomic>
#include <future>
#include <cstdio>
#include <format>
#include <functional>
#include <iostream>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <ranges>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <variant>
#include <vector>

static int failures = 0;
#define CHECK(c)                                                               \
  do {                                                                         \
    if (!(c)) {                                                                \
      std::printf("FAIL line %d: %s\n", __LINE__, #c);                         \
      ++failures;                                                              \
    }                                                                          \
  } while (0)

struct Tracker {
  static int live;
  int id;
  explicit Tracker(int i) : id(i) { ++live; }
  ~Tracker() { --live; }
};
int Tracker::live = 0;

struct MyError : std::runtime_error {
  int code;
  MyError(const std::string &m, int c) : std::runtime_error(m), code(c) {}
};

[[gnu::noinline]] void thrower(int depth) {
  Tracker t(depth);
  if (depth == 0)
    throw MyError("deep", 42);
  thrower(depth - 1);
}

struct Base {
  virtual ~Base() = default;
  virtual std::string name() const { return "base"; }
};
struct Derived : Base {
  std::string name() const override { return "derived"; }
};

thread_local int tls_counter = 0;

int main() {
  // Exceptions through several frames, with destructors run on the way.
  try {
    thrower(5);
    CHECK(false);
  } catch (const MyError &e) {
    CHECK(e.code == 42);
    CHECK(std::string(e.what()) == "deep");
  }
  CHECK(Tracker::live == 0);

  // Exceptions thrown by the library itself.
  try {
    std::vector<int> v;
    (void)v.at(3);
    CHECK(false);
  } catch (const std::out_of_range &) {
  }
  try {
    throw 7;
  } catch (int x) {
    CHECK(x == 7);
  }

  // RTTI and virtual dispatch.
  std::unique_ptr<Base> b = std::make_unique<Derived>();
  CHECK(b->name() == "derived");
  CHECK(dynamic_cast<Derived *>(b.get()) != nullptr);
  CHECK(std::string(typeid(*b).name()).find("Derived") != std::string::npos);

  // Containers, algorithms, lambdas, std::function.
  std::map<std::string, int> m{{"g3", 750}, {"g4", 7400}, {"g5", 970}};
  CHECK(m.at("g4") == 7400);
  std::vector<int> v{5, 3, 9, 1, 7};
  std::sort(v.begin(), v.end());
  CHECK(v.front() == 1 && v.back() == 9);
  std::function<int(int)> sq = [](int x) { return x * x; };
  CHECK(sq(12) == 144);

  // C++20: ranges, std::format.
  auto evens = v | std::views::filter([](int x) { return x % 2 == 1; }) |
               std::views::transform([](int x) { return x * 10; });
  int sum = 0;
  for (int x : evens)
    sum += x;
  CHECK(sum == 250);
  CHECK(std::format("{}-{:04x}-{:.2f}", "ppc", 970, 3.14159) == "ppc-03ca-3.14");

  // optional, variant, shared_ptr.
  std::optional<int> o;
  CHECK(!o.has_value());
  o = 5;
  CHECK(*o == 5);
  std::variant<int, std::string> var = std::string("leopard");
  CHECK(std::get<std::string>(var) == "leopard");
  auto sp = std::make_shared<Tracker>(1);
  {
    auto sp2 = sp;
    CHECK(sp.use_count() == 2);
  }
  CHECK(sp.use_count() == 1);

  // iostream and stringstream (locale, long double).
  std::ostringstream os;
  os << 42 << ' ' << 2.5 << ' ' << 1.25L;
  CHECK(os.str() == "42 2.5 1.25");

  // Threads, mutex, atomics, thread_local.
  std::atomic<int> counter{0};
  std::mutex mu;
  long total = 0;
  std::vector<std::thread> threads;
  for (int t = 0; t < 4; ++t)
    threads.emplace_back([&] {
      for (int i = 0; i < 1000; ++i) {
        ++tls_counter;
        counter.fetch_add(1);
        std::lock_guard<std::mutex> g(mu);
        total += 1;
      }
      CHECK(tls_counter == 1000);
    });
  for (auto &t : threads)
    t.join();
  CHECK(counter.load() == 4000);
  CHECK(total == 4000);
  CHECK(tls_counter == 0);

  // An exception thrown in a thread and passed back.
  std::exception_ptr ep;
  std::thread([&] {
    try {
      throw MyError("from thread", 9);
    } catch (...) {
      ep = std::current_exception();
    }
  }).join();
  try {
    std::rethrow_exception(ep);
  } catch (const MyError &e) {
    CHECK(e.code == 9);
  }

  // atomic_flag on a 4-byte bool (clang once overran its result temporary,
  // and the optimizer then deleted everything after test_and_set).
  std::atomic_flag flag;
  flag.clear();
  CHECK(!flag.test_and_set());
  CHECK(flag.test_and_set());
  // std::async / futures set a retrieved flag with test_and_set.
  auto fut = std::async(std::launch::deferred, [] { return 41 + 1; });
  CHECK(fut.get() == 42);

  std::cout << (failures ? "FAILED " : "all passed ") << failures << std::endl;
  return failures != 0;
}
