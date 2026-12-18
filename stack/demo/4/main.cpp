#include "coroutine.hpp"
#include "co_loop.hpp"
#include <chrono>
#include <functional>
#include <initializer_list>
#include <iostream>
#include <print>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>
using namespace std;

namespace {

using namespace std::string_literals;

void check(bool condition, const char* message) {
    if (!condition)
        throw std::runtime_error(message);
}

void check_order(const std::vector<std::string>& actual,
                 std::initializer_list<const char*> expected) {
    std::cout << "  order: ";
    for (std::size_t i = 0; i < actual.size(); ++i)
        std::cout << (i == 0 ? "" : " -> ") << actual[i];
    std::cout << '\n';
    check(actual.size() == expected.size(), "unexpected number of steps");
    std::size_t i = 0;
    for (const auto* step : expected)
        check(actual[i++] == step, "unexpected execution order");
}

void check_root() {
    check(yq::CoroutineCore::co_cur_handle == &yq::CoroutineCore::co_root,
          "current coroutine did not return to root");
}

void test_void_yield_across_function() {
    std::vector<std::string> order;
    auto work = [&order] {
        order.push_back("function.begin");
        yq::co::yield(); // 普通函数不用接收或捕获协程对象。
        order.push_back("function.end");
    };
    yq::Coroutine<void> co([&order, &work] {
        order.push_back("task.begin");
        work();
        order.push_back("task.end");
    });
    check(order.empty(), "construction executed the task");
    co.resume();
    order.push_back("root.after-pause");
    check(co.status() == yq::CoroutineStatus::Suspended, "yield did not suspend");
    check_root();
    co.resume();
    co.result();
    order.push_back("root.after-finish");
    check(co.is_finished(), "second resume did not finish");
    check_root();
    check_order(order, {"task.begin", "function.begin", "root.after-pause",
                        "function.end", "task.end", "root.after-finish"});
}

void test_pause_and_final_values() {
    std::vector<std::string> order;
    yq::Coroutine<int> co([&order] {
        order.push_back("task.yield-10");
        yq::co::yield(10);
        order.push_back("task.yield-20");
        yq::co::yield(20);
        order.push_back("task.return-30");
        return 30;
    });
    yq::CoroutineBase& base = co;
    base.resume(); // 恢复执行与取结果分开。
    check(co.result() == 10 && !co.is_finished(), "first pause value is wrong");
    order.push_back("root.got-10");
    check(yq::co::resume(co) == 20 && !co.is_finished(), "second pause value is wrong");
    order.push_back("root.got-20");
    check(yq::co::resume(co) == 30 && co.is_finished(), "final value is wrong");
    order.push_back("root.got-30");
    bool rejected = false;
    try { static_cast<void>(co.result()); }
    catch (const yq::CoroutineException&) { rejected = true; }
    check(rejected, "result could be consumed twice");
    check_root();
    check_order(order, {"task.yield-10", "root.got-10", "task.yield-20",
                        "root.got-20", "task.return-30", "root.got-30"});
}

void test_type_mismatch_and_string_values() {
    std::vector<std::string> order;
    yq::Coroutine<std::string> co([&order] {
        bool rejected = false;
        try { yq::co::yield(123); } // int 不等于当前协程的 string 结果类型。
        catch (const yq::CoroutineException&) {
            rejected = true;
            order.push_back("task.type-rejected");
        }
        check(rejected, "yield accepted a different result type");
        check(yq::CoroutineCore::co_cur_handle->status == yq::CoroutineStatus::Running,
              "type mismatch suspended the task");
        yq::co::yield("working"s);
        order.push_back("task.finish");
        return "done"s;
    });
    co.resume();
    check(co.result() == "working"s && !co.is_finished(), "string pause value is wrong");
    order.push_back("root.got-working");
    co.resume();
    check(co.result() == "done"s && co.is_finished(), "string final value is wrong");
    order.push_back("root.got-done");
    check_root();
    check_order(order, {"task.type-rejected", "root.got-working", "task.finish", "root.got-done"});
}

void test_nested_coroutines() {
    std::vector<std::string> order;
    yq::Coroutine<int> outer([&order] {
        auto* outer_core = yq::CoroutineCore::co_cur_handle;
        yq::Coroutine<std::string> inner([&order] {
            order.push_back("inner.yield");
            yq::co::yield("inner pause"s);
            order.push_back("inner.finish");
            return "inner done"s;
        });
        inner.resume();
        check(inner.result() == "inner pause"s, "inner pause value is wrong");
        check(yq::CoroutineCore::co_cur_handle == outer_core, "inner pause did not restore outer");
        order.push_back("outer.after-inner-pause");
        inner.resume();
        check(inner.result() == "inner done"s && inner.is_finished(), "inner did not finish");
        check(yq::CoroutineCore::co_cur_handle == outer_core, "inner finish did not restore outer");
        order.push_back("outer.after-inner-finish");
        // inner 已结束但对象尚未析构；此时全局 yield 必须使用 outer 的 int 槽位。
        yq::co::yield(100);
        order.push_back("outer.finish");
        return 200;
    });
    outer.resume();
    check(outer.result() == 100 && !outer.is_finished(), "outer did not pause back to root");
    order.push_back("root.got-100");
    check_root();
    outer.resume();
    check(outer.result() == 200 && outer.is_finished(), "outer final value is wrong");
    order.push_back("root.got-200");
    check_root();
    check_order(order, {"inner.yield", "outer.after-inner-pause", "inner.finish",
                        "outer.after-inner-finish", "root.got-100", "outer.finish", "root.got-200"});
}

void test_move_only_results() {
    yq::Coroutine<std::unique_ptr<int>> co([] {
        yq::co::yield(std::make_unique<int>(7));
        return std::make_unique<int>(8);
    });
    co.resume();
    auto paused = co.result();
    check(paused && *paused == 7 && !co.is_finished(), "move-only pause value is wrong");
    co.resume();
    auto finished = co.result();
    check(finished && *finished == 8 && co.is_finished(), "move-only final value is wrong");
    check_root();
}

struct TaskLocal {
    bool& destroyed;
    ~TaskLocal() { destroyed = true; }
};

void test_cancellation_cleanup() {
    std::vector<std::string> order;
    bool destroyed = false;
    {
        yq::Coroutine<void> co([&order, &destroyed] {
            TaskLocal local{destroyed};
            order.push_back("task.pause");
            try { yq::co::yield(); }
            catch (const yq::Cancelled&) { order.push_back("task.caught-cancel"); }
            order.push_back("task.try-yield-again");
            yq::co::yield(); // 仍处于 Cancelling，必须抛出并展开任务栈。
            order.push_back("task.unexpected-continue");
        });
        co.resume();
        check(!destroyed, "yield destroyed a task local");
        order.push_back("root.destroy");
    }
    order.push_back("root.after-destroy");
    check(destroyed, "destruction did not unwind the paused task");
    check_root();
    check_order(order, {"task.pause", "root.destroy", "task.caught-cancel",
                        "task.try-yield-again", "root.after-destroy"});
}

void test_root_yield_and_task_exception() {
    bool rejected = false;
    try { yq::co::yield(); }
    catch (const yq::CoroutineException&) { rejected = true; }
    check(rejected, "root was allowed to yield without a value");
    rejected = false;
    try { yq::co::yield(10); }
    catch (const yq::CoroutineException&) { rejected = true; }
    check(rejected, "root was allowed to yield a value");
    check_root();

    struct TaskError : std::runtime_error {
        TaskError() : std::runtime_error("task failed") {}
    };
    bool destroyed = false;
    yq::Coroutine<int> co([&destroyed]() -> int {
        TaskLocal local{destroyed};
        yq::co::yield(1);
        throw TaskError{};
    });
    co.resume();
    check(co.result() == 1 && !destroyed, "pause before task exception failed");
    bool caught = false;
    try { co.resume(); }
    catch (const TaskError&) { caught = true; }
    check(caught && destroyed && co.is_finished(), "task exception was lost or did not unwind locals");
    check_root();
    yq::Coroutine<int> next([] { return 42; });
    next.resume();
    check(next.result() == 42, "could not run a new coroutine after a task exception");
}

void test_coroutine_move() {
    std::vector<std::string> order;
    yq::Coroutine<int> source([&order] {
        order.push_back("source.1");
        yq::co::yield(10);
        order.push_back("source.2");
        return 20;
    });
    yq::Coroutine<int> moved_ctor(std::move(source));
    check(source.status() == yq::CoroutineStatus::Uninitailized,
          "moved-from coroutine did not become uninitialized");
    check(moved_ctor.status() == yq::CoroutineStatus::Ready,
          "move-constructed coroutine is not ready");

    yq::Coroutine<int> target([&order] {
        order.push_back("target.unused");
        return 99;
    });
    target = std::move(moved_ctor);
    check(moved_ctor.status() == yq::CoroutineStatus::Uninitailized,
          "move-assigned source did not become uninitialized");

    source = std::move(target);
    check(target.status() == yq::CoroutineStatus::Uninitailized,
          "reassigned source did not become uninitialized");

    source.resume();
    check(source.result() == 10 && !source.is_finished(), "moved coroutine pause value is wrong");
    source.resume();
    check(source.result() == 20 && source.is_finished(), "moved coroutine final value is wrong");
    check_root();
    check_order(order, {"source.1", "source.2"});
}

void test_coroutine(auto& test) {
    std::cout << "\n=== Coroutine tests ===\n";
    test("void yield across an ordinary function", test_void_yield_across_function);
    test("pause values and final value", test_pause_and_final_values);
    test("type mismatch and string values", test_type_mismatch_and_string_values);
    test("nested coroutines with different result types", test_nested_coroutines);
    test("move-only pause and final values", test_move_only_results);
    test("cancellation unwinds task locals and rejects a new yield", test_cancellation_cleanup);
    test("root yield rejection and task exception", test_root_yield_and_task_exception);
    test("move construct and move assign ready coroutine", test_coroutine_move);
}

void yield_in_ordinary_function(std::vector<std::string>& order, const char* tag) {
    order.push_back(std::string(tag) + ".before-yield");
    yq::co::yield();
    order.push_back(std::string(tag) + ".after-yield");
}

void test_loop_round_robin() {
    yq::CoLoop loop;
    std::vector<std::string> order;
    loop.spawn([&order] {
        order.push_back("A.1");
        yq::co::yield();
        order.push_back("A.2");
    });
    loop.spawn([&order](int count) {
        for (int index = 1; index <= count; ++index) {
            order.push_back("B." + std::to_string(index));
            if (index < count) {
                yq::co::yield();
            }
        }
    }, 2);
    check(order.empty(), "spawn executed the task immediately");
    loop.run();
    check(loop.empty(), "loop was not empty after run");
    check_root();
    check_order(order, {"A.1", "B.1", "A.2", "B.2"});
}

void test_loop_spawn_during_run() {
    yq::CoLoop loop;
    std::vector<std::string> order;
    loop.spawn([&loop, &order] {
        order.push_back("parent.1");
        loop.spawn([&order] {
            order.push_back("child.1");
            yq::co::yield();
            order.push_back("child.2");
        });
        yq::co::yield();
        order.push_back("parent.2");
    });
    loop.spawn([&order] {
        order.push_back("sibling.work");
    });
    loop.run();
    check_root();
    check_order(order, {"parent.1", "sibling.work", "child.1", "parent.2", "child.2"});
}

void test_loop_yield_in_ordinary_function() {
    yq::CoLoop loop;
    std::vector<std::string> order;
    loop.spawn([&order] { yield_in_ordinary_function(order, "A"); });
    loop.spawn([&order] { order.push_back("B.work"); });
    loop.run();
    check_root();
    check_order(order, {"A.before-yield", "B.work", "A.after-yield"});
}

void test_loop_exception_and_reuse() {
    struct TaskError : std::runtime_error {
        TaskError() : std::runtime_error("loop task failed") {}
    };
    yq::CoLoop loop;
    bool destroyed = false;
    bool queued_ran = false;
    loop.spawn([&destroyed] {
        TaskLocal local{destroyed};
        yq::co::yield();
    });
    loop.spawn([] { throw TaskError{}; });
    loop.spawn([&queued_ran] { queued_ran = true; });
    bool caught = false;
    try { loop.run(); }
    catch (const TaskError&) { caught = true; }
    check(caught && destroyed && !queued_ran && loop.empty(),
          "loop exception did not unwind remaining tasks or clear the queue");
    check_root();

    int counter = 0;
    loop.spawn([](int& value) { ++value; }, std::ref(counter));
    loop.run();
    check(counter == 1, "loop could not be reused after an exception");
}

void test_loop_invalid_run() {
    yq::CoLoop loop;
    bool rejected = false;
    loop.spawn([&loop, &rejected] {
        try { loop.run(); }
        catch (const yq::CoroutineException&) { rejected = true; }
    });
    loop.run();
    check(rejected, "recursive loop.run() was not rejected");
    check_root();
}

using namespace std::chrono_literals;

void sleep_in_ordinary_function(std::chrono::milliseconds delay) {
    yq::co::sleep(delay);
}

void test_loop_sleep_and_other_work() {
    yq::CoLoop loop;
    std::vector<std::string> order;
    std::chrono::steady_clock::duration elapsed{};
    loop.spawn([&order, &elapsed] {
        order.push_back("slow.begin");
        const auto before = std::chrono::steady_clock::now();
        sleep_in_ordinary_function(20ms);
        elapsed = std::chrono::steady_clock::now() - before;
        order.push_back("slow.end");
    });
    loop.spawn([&order] {
        order.push_back("fast.work");
    });
    loop.run();
    check(elapsed >= 20ms, "sleep woke up earlier than requested");
    check_root();
    check_order(order, {"slow.begin", "fast.work", "slow.end"});
}

void test_loop_sleep_ordering() {
    yq::CoLoop loop;
    std::vector<std::string> order;
    loop.spawn([&order] {
        order.push_back("A.sleep");
        yq::co::sleep(40ms);
        order.push_back("A.wake");
    });
    loop.spawn([&order] {
        order.push_back("B.sleep");
        yq::co::sleep(10ms);
        order.push_back("B.wake");
    });
    loop.run();
    check_root();
    check_order(order, {"A.sleep", "B.sleep", "B.wake", "A.wake"});
}

void test_loop_sleep_zero() {
    yq::CoLoop loop;
    std::vector<std::string> order;
    loop.spawn([&order] {
        order.push_back("A.1");
        yq::co::sleep(0ms);
        order.push_back("A.2");
    });
    loop.spawn([&order] {
        order.push_back("B.1");
        yq::co::sleep(0ms);
        order.push_back("B.2");
    });
    loop.run();
    check_root();
    check_order(order, {"A.1", "B.1", "A.2", "B.2"});
}

void test_loop_sleep_exception_unwinds_sleepers() {
    struct TaskError : std::runtime_error {
        TaskError() : std::runtime_error("sleep loop failed") {}
    };
    yq::CoLoop loop;
    bool destroyed = false;
    bool after_sleep = false;
    loop.spawn([&destroyed, &after_sleep] {
        TaskLocal local{destroyed};
        yq::co::sleep(1h);
        after_sleep = true;
    });
    loop.spawn([] { throw TaskError{}; });
    bool caught = false;
    try { loop.run(); }
    catch (const TaskError&) { caught = true; }
    check(caught && destroyed && !after_sleep && loop.empty(),
          "exception did not unwind sleeping task locals");
    check_root();
}

void test_loop_sleep_invalid_contexts() {
    bool root_rejected = false;
    try { yq::co::sleep(0ms); }
    catch (const yq::CoroutineException&) { root_rejected = true; }
    check(root_rejected, "sleep outside loop was accepted");

    yq::CoLoop loop;
    bool inner_rejected = false;
    loop.spawn([&inner_rejected] {
        yq::Coroutine<void> inner([&inner_rejected] {
            try { yq::co::sleep(1h); }
            catch (const yq::CoroutineException&) { inner_rejected = true; }
        });
        inner.resume();
        yq::co::yield();
    });
    loop.run();
    check(inner_rejected, "unmanaged inner coroutine was allowed to sleep the loop task");
    check_root();
}

void test_loop_sleep_until() {
    bool root_rejected = false;
    try { yq::co::sleep_until(yq::CoLoop::Clock::now()); }
    catch (const yq::CoroutineException&) { root_rejected = true; }
    check(root_rejected, "sleep_until outside loop was accepted");

    yq::CoLoop loop;
    std::vector<std::string> order;
    const auto deadline = yq::CoLoop::Clock::now() + 20ms;
    yq::CoLoop::Clock::time_point woke_at{};
    loop.spawn([&order, deadline, &woke_at] {
        order.push_back("future.before");
        yq::co::sleep_until(deadline);
        woke_at = yq::CoLoop::Clock::now();
        order.push_back("future.after");
    });
    loop.spawn([&order] {
        order.push_back("past.1");
        yq::co::sleep_until(yq::CoLoop::Clock::now() - 10ms);
        order.push_back("past.2");
    });
    loop.spawn([&order] {
        order.push_back("other.work");
    });
    loop.run();
    check(woke_at >= deadline, "sleep_until woke up before deadline");
    check_root();
    check_order(order, {"future.before", "past.1", "other.work", "past.2", "future.after"});
}

void test_loop_add_task() {
    yq::CoLoop loop;
    std::vector<std::string> order;

    yq::Coroutine<void> first([&order] {
        order.push_back("first.1");
        yq::co::yield();
        order.push_back("first.2");
    });
    yq::Coroutine<int> second([&order] {
        order.push_back("second.work");
        return 7;
    });
    loop.add_task(std::move(first));
    loop.add_task(std::move(second));
    check(first.status() == yq::CoroutineStatus::Uninitailized,
          "add_task did not move out coroutine");

    bool moved_from_rejected = false;
    try { loop.add_task(std::move(first)); }
    catch (const yq::CoroutineException&) { moved_from_rejected = true; }
    check(moved_from_rejected, "add_task accepted a moved-from coroutine");

    yq::Coroutine<void> suspended([] { yq::co::yield(); });
    suspended.resume();
    bool suspended_rejected = false;
    try { loop.add_task(std::move(suspended)); }
    catch (const yq::CoroutineException&) { suspended_rejected = true; }
    check(suspended_rejected, "add_task accepted a suspended coroutine");

    yq::Coroutine<void> finished([] {});
    finished.resume();
    bool finished_rejected = false;
    try { loop.add_task(std::move(finished)); }
    catch (const yq::CoroutineException&) { finished_rejected = true; }
    check(finished_rejected, "add_task accepted a finished coroutine");

    loop.run();
    check_root();
    check_order(order, {"first.1", "second.work", "first.2"});
}

void test_coroutine_loop(auto& test) {
    std::cout << "\n=== Coroutine loop tests ===\n";
    test("loop round-robin order", test_loop_round_robin);
    test("loop spawn during run", test_loop_spawn_during_run);
    test("loop yield in ordinary function", test_loop_yield_in_ordinary_function);
    test("loop exception cleanup and reuse", test_loop_exception_and_reuse);
    test("loop rejects recursive run", test_loop_invalid_run);
    test("loop sleep runs other tasks while waiting", test_loop_sleep_and_other_work);
    test("loop sleep wakes tasks in deadline order", test_loop_sleep_ordering);
    test("loop sleep(0ms) yields one turn", test_loop_sleep_zero);
    test("loop sleep_until handles future and past deadlines", test_loop_sleep_until);
    test("loop exception unwinds sleeping tasks", test_loop_sleep_exception_unwinds_sleepers);
    test("loop rejects sleep outside running loop task", test_loop_sleep_invalid_contexts);
    test("loop add_task accepts ready and rejects invalid states", test_loop_add_task);
}

} // namespace

int test_main() {
    int passed = 0;
    int failed = 0;
    auto test = [&](const char* name, void (*body)()) {
        std::cout << "\n[TEST] " << name << std::endl;
        try {
            body();
            ++passed;
            std::cout << "[PASS] " << name << '\n';
        } catch (const std::exception& error) {
            ++failed;
            std::cout << "[FAIL] " << name << ": " << error.what() << '\n';
        } catch (...) {
            ++failed;
            std::cout << "[FAIL] " << name << ": unexpected exception\n";
        }
    };
    test_coroutine(test);
    test_coroutine_loop(test);
    std::cout << "\nResult: " << passed << " passed, " << failed << " failed\n";
    return failed == 0 ? 0 : 1;
}

int main() {
    return test_main();
    //yq::CoLoop loop;
    //loop.spawn([](){std::println("hello world");});
    //loop.run();
}
