#pragma once

#include "coroutine.hpp"
#include <deque>
#include <memory>
#include <type_traits>
#include <utility>

namespace yq {

class CoLoop {
public:
    CoLoop() = default;
    CoLoop(const CoLoop&) = delete;
    CoLoop& operator=(const CoLoop&) = delete;

    template<typename Func, typename... Args>
        requires std::invocable<std::decay_t<Func>, std::decay_t<Args>...>
    void spawn(Func&& func, Args&&... args) {
        using Result = std::remove_cvref_t<std::invoke_result_t<
            std::decay_t<Func>, std::decay_t<Args>...>>;
        m_ready.push_back(std::make_unique<Coroutine<Result>>(
            std::forward<Func>(func), std::forward<Args>(args)...));
    }

    void run() {
        if (m_running) {
            throw CoroutineException{"loop is already running"};
        }
        if (CoroutineCore::co_cur_handle != &CoroutineCore::co_root) {
            throw CoroutineException{"loop must run from root context"};
        }
        m_running = true;
        try {
            while (!m_ready.empty()) {
                auto task = std::move(m_ready.front());
                m_ready.pop_front();
                task->resume();
                if (!task->is_finished()) {
                    m_ready.push_back(std::move(task));
                }
            }
        } catch (...) {
            m_ready.clear();
            m_running = false;
            throw;
        }
        m_running = false;
    }

    bool empty() const noexcept {
        return m_ready.empty();
    }

private:
    std::deque<std::unique_ptr<CoroutineBase>> m_ready;
    bool m_running{false};
};

} // namespace yq
