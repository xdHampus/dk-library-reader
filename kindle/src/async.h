// Background work for the GTK app.
//
// Rules:
// - The GTK main thread never calls Core: every Core call blocks on the
//   network while holding Core's mutex. Run it with async() instead.
// - work() runs on a pool thread and may touch only what it captured by value
//   and A.core (thread-safe through its mutex). It must not touch App state,
//   GTK or GDK.
// - done() runs later on the main loop. A slot's result can arrive after the
//   user has moved on, so a callback that writes into App state first checks
//   its Slot generation and drops a stale answer.
// - An exception thrown by work() becomes an error string for done().
#pragma once
#include <glib.h>

#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace bg {

// A fixed number of threads draining one FIFO queue.
class Pool {
public:
    explicit Pool(int threads);
    ~Pool();
    Pool(const Pool&) = delete;
    Pool& operator=(const Pool&) = delete;
    void post(std::function<void()> task);
    // Drops what is still queued and joins the threads; tasks already
    // running finish first. Idempotent.
    void stop();

private:
    void loop();
    std::mutex m_;
    std::condition_variable cv_;
    std::deque<std::function<void()>> queue_;
    std::vector<std::thread> threads_;
    bool stopping_ = false;
};

// Core calls (serialized by Core's mutex anyway, so two threads are enough
// to keep one queued behind a slow request) and cover downloads, which do
// not take Core's mutex and may run beside them.
Pool& general();
Pool& covers();
// Stops both pools; call after gtk_main() returns, before Core goes away.
void shutdown();

// Tasks posted and not yet delivered to the main loop; the screenshot
// driver waits for 0.
extern std::atomic<int> pending;

// Runs f on the GTK main loop.
void onMain(std::function<void()> f);

// The message for an exception escaping a worker.
std::string failureMessage(const char* what);

}  // namespace bg

// Runs work(err) on `pool`, then done(result, err) on the main loop.
template <typename T>
void async(std::function<T(std::string& err)> work, std::function<void(T, std::string)> done,
           bg::Pool& pool = bg::general()) {
    ++bg::pending;
    pool.post([work = std::move(work), done = std::move(done)]() {
        auto result = std::make_shared<T>();
        auto err = std::make_shared<std::string>();
        try {
            *result = work(*err);
        } catch (const std::exception& e) {
            *result = T();
            *err = bg::failureMessage(e.what());
        } catch (...) {
            *result = T();
            *err = bg::failureMessage("unknown exception");
        }
        bg::onMain([done, result, err]() {
            done(std::move(*result), *err);
            --bg::pending;
        });
    });
}

// One kind of thing a screen loads (a title, a search, the loans). Each load
// takes a new generation; an answer for an older one is stale and dropped,
// so opening title 1 then title 2 never lets title 1's answer win.
struct Slot {
    unsigned gen = 0;
    bool loading = false;
    std::string err;
    unsigned start() {
        loading = true;
        err.clear();
        return ++gen;
    }
    // On the main loop when the answer for `g` arrives: false if stale.
    bool finish(unsigned g, const std::string& e) {
        if (g != gen) return false;
        loading = false;
        err = e;
        return true;
    }
    // Forget whatever is in flight, and any error.
    void cancel() {
        ++gen;
        loading = false;
        err.clear();
    }
};
