# stack/demo/4

极简轮转协程循环（`co_loop.hpp`），直接基于 `CoroutineBase` 与 `yq::co::yield()` 实现 FIFO 轮转调度。

- `CoLoop::spawn(func, args...)` 将任务包装为 `Coroutine<Result>` 放入就绪队列 `std::deque<std::unique_ptr<CoroutineBase>>`，不立即执行。
- `CoLoop::run()` 每次取出队头任务调用 `resume()`，未结束则放回队尾；任务内通过 `yq::co::yield()` 主动让出执行权。
- 任一任务抛出异常时，清空队列（借由 `~Coroutine()` 自动展开并清理剩余暂停任务），随后回抛原异常。
