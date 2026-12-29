/**
 * @file
 * @brief Checks C++ on newlib: exceptions, RTTI, streams, files and threads.
 */

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <fstream>
#include <future>
#include <iostream>
#include <memory>
#include <mutex>
#include <queue>
#include <semaphore>
#include <set>
#include <shared_mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <typeinfo>
#include <vector>

namespace fs = std::filesystem;
using namespace std::chrono_literals;

static int g_failed;

static void Check(bool ok, const char *what)
{
    std::cout << (ok ? "ok   " : "FAIL ") << what << std::endl;
    g_failed += !ok;
}

struct Counted {
    static inline std::atomic<int> live;
    Counted() { live++; }
    ~Counted() { live--; }
};

struct Shape {
    virtual ~Shape() = default;
};
struct Square : Shape {
};
struct Circle : Shape {
};

static void Throw(int depth)
{
    Counted c;
    if (depth == 0)
        throw std::runtime_error("deep");
    Throw(depth - 1);
}

static void TestLanguage()
{
    std::string caught;
    try {
        Throw(10);
    } catch (const std::exception &e) {
        caught = e.what();
    }
    Check(caught == "deep" && Counted::live == 0, "throw runs destructors");
    bool range = false;
    try {
        (void)std::vector<int>(2).at(9);
    } catch (const std::out_of_range &) {
        range = true;
    }
    Check(range, "library throws");
    std::unique_ptr<Shape> s = std::make_unique<Square>();
    Check(dynamic_cast<Square *>(s.get()) && !dynamic_cast<Circle *>(s.get()), "dynamic_cast");
    Check(typeid(*s) == typeid(Square), "typeid");
}

static void TestFiles()
{
    std::set<fs::path> want, got;
    for (int i = 0; i < 20; i++) {
        fs::path p = "/cxxhost" + std::to_string(i) + ".tmp";
        std::ofstream(p) << "line " << i << '\n';
        want.insert(p);
    }
    std::string word;
    int n = -1;
    std::ifstream("/cxxhost7.tmp") >> word >> n;
    Check(word == "line" && n == 7, "fstream");
    Check(fs::file_size("/cxxhost7.tmp") == 7, "file_size");
    for (const auto &e : fs::directory_iterator("/"))
        if (e.is_regular_file() && e.path().extension() == ".tmp" && want.contains(e.path()))
            got.insert(e.path());
    Check(got == want, "directory_iterator");
    bool deep = false;
    for (const auto &e : fs::recursive_directory_iterator("/"))
        deep |= e.path() == "/bin/cxxhost" && e.is_regular_file();
    Check(deep, "recursive_directory_iterator");
    std::error_code ec;
    Check(fs::directory_iterator("/none", ec) == fs::directory_iterator() && ec,
          "missing directory");
    uintmax_t removed = 0;
    for (const auto &p : want)
        removed += fs::remove_all(p);
    Check(removed == want.size() && !fs::exists("/cxxhost7.tmp"), "remove_all");
}

static void TestThreads()
{
    std::mutex m;
    std::once_flag once;
    int total = 0, runs = 0;
    std::atomic<int> caught = 0, made = 0;
    std::vector<std::thread> threads;
    for (int t = 0; t < 6; t++)
        threads.emplace_back([&] {
            struct Slow {
                Slow(std::atomic<int> &n)
                {
                    std::this_thread::sleep_for(5ms);
                    n++;
                }
            };
            static Slow slow(made);
            std::call_once(once, [&] { runs++; });
            for (int i = 0; i < 2000; i++) {
                std::string s(i % 200, 'x');
                try {
                    if (i % 10 == 0)
                        Throw(3);
                } catch (const std::runtime_error &) {
                    caught++;
                }
                std::lock_guard lock(m);
                total++;
            }
        });
    for (auto &t : threads)
        t.join();
    Check(total == 12000 && caught == 1200 && Counted::live == 0, "threads throw and lock");
    Check(runs == 1 && made == 1, "call_once and static locals");

    std::condition_variable cv;
    std::queue<int> q;
    long sum = 0;
    std::thread consumer([&] {
        for (int got = 0; got < 500; got++) {
            std::unique_lock lock(m);
            cv.wait(lock, [&] { return !q.empty(); });
            sum += q.front();
            q.pop();
        }
    });
    for (int i = 0; i < 500; i++) {
        std::lock_guard lock(m);
        q.push(i);
        cv.notify_one();
    }
    consumer.join();
    Check(sum == 124750, "condition_variable");

    auto start = std::chrono::steady_clock::now();
    {
        std::unique_lock lock(m);
        bool ready = cv.wait_for(lock, 50ms, [] { return false; });
        auto took = std::chrono::steady_clock::now() - start;
        Check(!ready && took >= 45ms && took < 500ms, "wait_for times out");
    }
    std::timed_mutex tm;
    tm.lock();
    bool locked = true;
    std::thread([&] { locked = tm.try_lock_for(20ms); }).join();
    tm.unlock();
    Check(!locked, "timed_mutex");
    std::recursive_mutex rm;
    rm.lock();
    rm.lock();
    rm.unlock();
    std::thread([&] { locked = rm.try_lock(); }).join();
    rm.unlock();
    Check(!locked, "recursive_mutex");

    std::atomic<int> done = 0;
    for (int i = 0; i < 40; i++)
        std::thread([&] { done++; }).detach();
    for (int i = 0; i < 100 && done < 40; i++)
        std::this_thread::sleep_for(10ms);
    Check(done == 40, "detach");
}

static void TestMore()
{
    auto f = std::async(std::launch::async, [] { return 42; });
    Check(f.get() == 42, "async");
    std::promise<int> p;
    auto pf = p.get_future();
    std::thread([&] { p.set_exception(std::make_exception_ptr(std::runtime_error("x"))); }).join();
    bool threw = false;
    try {
        pf.get();
    } catch (const std::runtime_error &) {
        threw = true;
    }
    Check(threw, "promise carries an exception");
    std::counting_semaphore<4> sem(0);
    std::jthread j([&](std::stop_token st) {
        while (!st.stop_requested())
            std::this_thread::sleep_for(1ms);
        sem.release();
    });
    j.request_stop();
    sem.acquire();
    Check(true, "jthread and semaphore");
    std::shared_mutex sm;
    sm.lock_shared();
    bool shared = false, excl = true;
    std::thread([&] {
        shared = sm.try_lock_shared();
        if (shared)
            sm.unlock_shared();
        excl = sm.try_lock();
    }).join();
    sm.unlock_shared();
    Check(shared && !excl, "shared_mutex");
}

int main()
{
    try {
        TestLanguage();
        TestFiles();
        TestThreads();
        TestMore();
    } catch (const std::exception &e) {
        std::cout << "uncaught: " << e.what() << std::endl;
        g_failed++;
    }
    std::cout << "cxxhost: " << g_failed << " failed" << std::endl;
    return g_failed != 0;
}
