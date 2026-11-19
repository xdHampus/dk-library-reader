#include "async.h"

#include "i18n.h"

namespace bg {

std::atomic<int> pending{0};

Pool::Pool(int threads) {
    for (int i = 0; i < threads; ++i) threads_.emplace_back([this]() { loop(); });
}

Pool::~Pool() { stop(); }

void Pool::post(std::function<void()> task) {
    {
        std::lock_guard<std::mutex> l(m_);
        if (stopping_) return;
        queue_.push_back(std::move(task));
    }
    cv_.notify_one();
}

void Pool::stop() {
    {
        std::lock_guard<std::mutex> l(m_);
        stopping_ = true;
        queue_.clear();
    }
    cv_.notify_all();
    for (auto& t : threads_)
        if (t.joinable()) t.join();
    threads_.clear();
}

void Pool::loop() {
    for (;;) {
        std::function<void()> task;
        {
            std::unique_lock<std::mutex> l(m_);
            cv_.wait(l, [this]() { return stopping_ || !queue_.empty(); });
            if (stopping_) return;
            task = std::move(queue_.front());
            queue_.pop_front();
        }
        task();
    }
}

Pool& general() {
    static Pool p(2);
    return p;
}

Pool& covers() {
    static Pool p(3);
    return p;
}

void shutdown() {
    covers().stop();
    general().stop();
}

void onMain(std::function<void()> f) {
    auto* cb = new std::function<void()>(std::move(f));
    g_idle_add_full(G_PRIORITY_DEFAULT_IDLE, [](gpointer p) -> gboolean {
        (*static_cast<std::function<void()>*>(p))();
        return FALSE;
    }, cb, [](gpointer p) { delete static_cast<std::function<void()>*>(p); });
}

std::string failureMessage(const char* what) {
    g_printerr("biblo: background task failed: %s\n", what);
    return tr("Something went wrong.");
}

}  // namespace bg
