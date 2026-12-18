#pragma once

#include "coroutine.hpp"
#include <chrono>
#include <deque>
#include <map>
#include <memory>
#include <optional>
#include <thread>
#include <type_traits>
#include <utility>

namespace yq {

class CoLoop {
public:
    using Clock = std::chrono::steady_clock;

    CoLoop() = default;
    CoLoop(const CoLoop&) = delete;
    CoLoop& operator=(const CoLoop&) = delete;

    template<typename Func, typename... Args>
        requires std::invocable<std::decay_t<Func>, std::decay_t<Args>...>
    void spawn(Func&& func, Args&&... args) {
        using Result = std::remove_cvref_t<std::invoke_result_t<
            std::decay_t<Func>, std::decay_t<Args>...>>;

        add_task<Result>(Coroutine<Result>(std::forward<Func>(func), std::forward<Args>(args)...));
    }


    template<typename Result>
    void add_task(Coroutine<Result>&& co) {
        if (co.status() != CoroutineStatus::Ready) {
            throw CoroutineException{"task coroutine must be ready"};
        }
        m_ready.push_back(std::make_unique<Coroutine<Result>>(std::move(co)));
    }

    template<typename Rep, typename Period, typename Result>
    void register_tick(std::chrono::duration<Rep, Period> delay, Coroutine<Result>&& co) {
        
    }

    template<typename Rep, typename Period, typename Result, typename Func>
        requires std::invocable<std::decay_t<Func>>
        && std::same_as<std::remove_cvref_t<std::invoke_result_t<std::decay_t<Func>>>, bool>
    void register_persist_tick(std::chrono::duration<Rep, Period> delay, Coroutine<Result>&& co, Func&& func) {
        
    }

    template<typename Rep, typename Period>
    void sleep(std::chrono::duration<Rep, Period> delay) {
        const auto duration = std::chrono::duration_cast<Clock::duration>(delay);
        if (duration <= Clock::duration::zero()) {
            sleep_until((Clock::time_point::min)());
            return;
        }
        sleep_until(Clock::now() + duration);
    }

    void sleep_until(Clock::time_point wake_at) {
        if (m_current_task == nullptr) {
            throw CoroutineException{"sleep must be called inside a running loop task"};
        }
        if (wake_at <= Clock::now()) {
            m_current_task->yield();
            return;
        }
        m_pending_wake_at = wake_at;
        try {
            m_current_task->yield();
        } catch (...) {
            m_pending_wake_at.reset();
            throw;
        }
    }

    template<typename Rep, typename Period>
    static void sleep_current(std::chrono::duration<Rep, Period> delay) {
        if (s_current_loop == nullptr) {
            throw CoroutineException{"sleep must be called inside a running loop task"};
        }
        s_current_loop->sleep(delay);
    }

    static void sleep_current_until(Clock::time_point wake_at) {
        if (s_current_loop == nullptr) {
            throw CoroutineException{"sleep must be called inside a running loop task"};
        }
        s_current_loop->sleep_until(wake_at);
    }

    void run() {
        if (m_running) {
            throw CoroutineException{"loop is already running"};
        }
        if (CoroutineCore::co_cur_handle != &CoroutineCore::co_root) {
            throw CoroutineException{"loop must run from root context"};
        }
        m_running = true;
        s_current_loop = this;
        try {
            while (!m_ready.empty() || !m_sleeping.empty()) {
                wake_due_tasks();
                if (m_ready.empty()) {
                    std::this_thread::sleep_until(m_sleeping.begin()->first);
                    wake_due_tasks();
                }
                if (m_ready.empty()) {
                    continue;
                }
                auto task = std::move(m_ready.front());
                m_ready.pop_front();
                m_current_task = task.get();
                m_pending_wake_at.reset();
                task->resume();
                m_current_task = nullptr;
                if (!task->is_finished()) {
                    if (m_pending_wake_at.has_value()) {
                        m_sleeping.emplace(*m_pending_wake_at, std::move(task));
                        m_pending_wake_at.reset();
                    } else {
                        // task yiled了，继续加入到队列
                        m_ready.push_back(std::move(task));
                    }
                }
            }
        } catch (...) {
            m_current_task = nullptr;
            m_pending_wake_at.reset();
            m_ready.clear();
            m_sleeping.clear();
            s_current_loop = nullptr;
            m_running = false;
            throw;
        }
        s_current_loop = nullptr;
        m_running = false;
    }

    bool empty() const noexcept {
        return m_ready.empty() && m_sleeping.empty();
    }

private:
    void wake_due_tasks() {
        const auto now = Clock::now();
        while (!m_sleeping.empty() && m_sleeping.begin()->first <= now) {
            auto it = m_sleeping.begin();
            m_ready.push_back(std::move(it->second));
            m_sleeping.erase(it);
        }
    }

    inline static thread_local CoLoop* s_current_loop{nullptr};
    std::deque<std::unique_ptr<CoroutineBase>> m_ready;
    std::multimap<Clock::time_point, std::unique_ptr<CoroutineBase>> m_sleeping;
    CoroutineBase* m_current_task{nullptr};
    std::optional<Clock::time_point> m_pending_wake_at;
    bool m_running{false};
};

namespace co {

template<typename Rep, typename Period>
inline void sleep(std::chrono::duration<Rep, Period> delay) {
    CoLoop::sleep_current(delay);
}

inline void sleep_until(CoLoop::Clock::time_point wake_at) {
    CoLoop::sleep_current_until(wake_at);
}

} // namespace co

} // namespace yq
