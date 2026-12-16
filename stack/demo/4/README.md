# stack/demo/4

极简轮转 + 定时休眠协程循环（`co_loop.hpp`），直接基于 `CoroutineBase` 与 `yq::co::yield()` 实现。

- `CoLoop::spawn(func, args...)` 将任务包装为 `Coroutine<Result>` 放入就绪队列 `std::deque<std::unique_ptr<CoroutineBase>>`，不立即执行。
- `CoLoop::run()` 每次取出队头任务调用 `resume()`，未结束则放回队尾；任务内通过 `yq::co::yield()` 主动让出执行权。
- `yq::co::sleep(delay)` / `yq::co::sleep_until(time_point)`（及对应的 `loop.sleep` / `loop.sleep_until`）记录唤醒时间并暂停当前任务，由 `CoLoop` 移入按唤醒时间排序的 `std::multimap`；无就绪任务时线程 `sleep_until` 最近的唤醒时间。非正延时或已过期时间点仅让出一次执行权。
- 任一任务抛出异常时，清空就绪队列和休眠集合（借由 `~Coroutine()` 自动展开并清理剩余暂停任务），随后回抛原异常。
