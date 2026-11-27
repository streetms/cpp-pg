#pragma once

#include <atomic>
#include <coroutine>
#include <exception>
#include <expected>
#include <functional>
#include <memory>
#include <optional>
#include <stdexcept>
#include <type_traits>
#include <utility>
#include <variant>

namespace db {
    namespace detail {
        template<typename Value>
        struct TaskResult {
            std::optional<std::expected<Value, std::exception_ptr>> result;

            template<typename T>
            void return_value(T&& value) {
                result.emplace(std::in_place, std::forward<T>(value));
            }
        };

        template<>
        struct TaskResult<void> {
            std::optional<std::expected<void, std::exception_ptr>> result;

            void return_void() { result.emplace(); }
        };
    }

    template<typename Value = void>
    class Task {
        template<typename>
        friend class Task;

        using Outcome = std::expected<Value, std::exception_ptr>;
        using Work = std::move_only_function<void()>;
        using Dispatch = std::function<void(Work)>;
        using Completion = std::move_only_function<void(Outcome&&)>;
        using Start = std::move_only_function<void(Completion)>;

    public:
        struct promise_type;

    private:
        using Handle = std::coroutine_handle<promise_type>;

        struct CoroutineState {
            Handle frame;

            explicit CoroutineState(Handle frame) noexcept : frame(frame) {}
            CoroutineState(CoroutineState&& other) noexcept
                : frame(std::exchange(other.frame, {})) {}

            ~CoroutineState() {
                if (frame) {
                    frame.destroy();
                }
            }
        };

        struct CallbackResult {
            std::atomic<std::coroutine_handle<>> continuation{};
            std::optional<Outcome> outcome;
        };

        struct CallbackState {
            Start start;
            Dispatch dispatch;
            // Completion can outlive the awaiting Task. Share only its result state.
            std::shared_ptr<CallbackResult> result = std::make_shared<CallbackResult>();

            explicit CallbackState(Start start) : start(std::move(start)) {}
            CallbackState(CallbackState&&) noexcept = default;

            ~CallbackState() {
                if (result) {
                    result->continuation.store({});
                }
            }
        };

        using State = std::variant<std::monostate, CoroutineState, CallbackState>;

    public:
        struct promise_type : detail::TaskResult<Value> {
            Dispatch dispatch;
            std::coroutine_handle<> continuation = std::noop_coroutine();
            std::move_only_function<void(Task)> completion;

            Task get_return_object() noexcept { return Task(Handle::from_promise(*this)); }
            std::suspend_always initial_suspend() const noexcept { return {}; }

            struct Finish {
                bool await_ready() const noexcept { return false; }
                void await_resume() const noexcept {}

                std::coroutine_handle<> await_suspend(Handle frame) const noexcept {
                    auto continuation = frame.promise().continuation;
                    if (frame.promise().completion) {
                        auto complete = std::move(frame.promise().completion);
                        complete(Task(frame));
                    }
                    return continuation;
                }
            };

            Finish final_suspend() const noexcept { return {}; }

            void unhandled_exception() noexcept {
                this->result.emplace(std::unexpect, std::current_exception());
            }

            template<typename Other>
            Task<Other>& await_transform(Task<Other>& task) {
                if (dispatch) {
                    task.dispatcher() = dispatch;
                }
                return task;
            }

            template<typename Other>
            Task<Other>&& await_transform(Task<Other>&& task) {
                await_transform(task);
                return std::move(task);
            }

            template<typename Awaitable>
            Awaitable&& await_transform(Awaitable&& awaitable) noexcept {
                return std::forward<Awaitable>(awaitable);
            }
        };

        // The starter receives a completion that it must invoke exactly once.
        // Objects captured by reference must outlive the work. Serialize destruction of an
        // awaiting coroutine with execution of its continuation.
        explicit Task(Start start) : state_(std::in_place_type<CallbackState>, std::move(start)) {}

        Task(Task&& other) noexcept : state_(std::move(other.state_)) {
            other.state_.template emplace<std::monostate>();
        }

        Task resume_on(Dispatch dispatch) && {
            dispatcher() = std::move(dispatch);
            return std::move(*this);
        }

        template<typename Dispatcher>
            requires (!std::is_copy_constructible_v<Dispatcher>)
        Task resume_on(Dispatcher dispatch) && {
            auto shared = std::make_shared<std::move_only_function<void(Work)>>(std::move(dispatch));
            Dispatch forwarded;
            if (*shared) {
                forwarded = [shared](Work work) { (*shared)(std::move(work)); };
            }
            return std::move(*this).resume_on(std::move(forwarded));
        }

        struct Awaiter {
            State state;

            explicit Awaiter(State&& state) noexcept : state(std::move(state)) {}
            Awaiter(Awaiter&&) noexcept = default;

            bool await_ready() const noexcept { return false; }

            std::coroutine_handle<> await_suspend(std::coroutine_handle<> continuation) {
                if (auto* coroutine = std::get_if<CoroutineState>(&state)) {
                    coroutine->frame.promise().continuation = continuation;
                    return coroutine->frame;
                }

                auto& callback = std::get<CallbackState>(state);
                auto result = callback.result;
                auto start = std::move(callback.start);
                auto dispatch = std::move(callback.dispatch);
                result->continuation.store(continuation);
                start([result, dispatch = std::move(dispatch)](Outcome&& outcome) mutable {
                    store_result(*result, std::move(outcome));
                    auto resume = [result] {
                        if (auto waiting = result->continuation.exchange({})) {
                            waiting.resume();
                        }
                    };
                    dispatch_or_run(std::move(dispatch), std::move(resume));
                });
                return std::noop_coroutine();
            }

            Value await_resume() { return Task::take_result(state); }
        };

        Awaiter operator co_await() {
            require_pending();
            Awaiter awaiter(std::move(state_));
            state_.template emplace<std::monostate>();
            return awaiter;
        }

        // Starts the task once and leaves this object empty.
        // Execution can outlive this object. The completion must not throw.
        void start(std::move_only_function<void(Task)> completion) {
            require_pending();
            start(dispatcher(), std::move(completion));
        }

        void start(Dispatch dispatch, std::move_only_function<void(Task)> completion) {
            require_pending();
            if (!completion) {
                throw std::invalid_argument("Task completion is empty");
            }
            if (auto* coroutine = std::get_if<CoroutineState>(&state_)) {
                auto frame = coroutine->frame;
                frame.promise().dispatch = std::move(dispatch);
                frame.promise().completion = std::move(completion);
                coroutine->frame = {};
                state_.template emplace<std::monostate>();
                frame.resume();
                return;
            }

            auto& callback = std::get<CallbackState>(state_);
            callback.dispatch = std::move(dispatch);
            auto start = std::move(callback.start);
            start([pending = Task(std::move(*this)), completion = std::move(completion)]
                (Outcome&& outcome) mutable {
                    auto& callback = std::get<CallbackState>(pending.state_);
                    store_result(*callback.result, std::move(outcome));
                    auto dispatch = std::move(callback.dispatch);
                    auto finish = [pending = std::move(pending), completion = std::move(completion)]() mutable {
                        completion(std::move(pending));
                    };
                    dispatch_or_run(std::move(dispatch), std::move(finish));
                });
        }

        Value take_result() && { return take_result(state_); }

    private:
        explicit Task(Handle frame) noexcept : state_(std::in_place_type<CoroutineState>, frame) {}

        void require_pending() const {
            if (std::holds_alternative<std::monostate>(state_)) {
                throw std::logic_error("Task is empty or already started");
            }
            if (auto* coroutine = std::get_if<CoroutineState>(&state_); coroutine && coroutine->frame.done()) {
                throw std::logic_error("Task is already completed");
            }
            if (auto* callback = std::get_if<CallbackState>(&state_); callback && !callback->start) {
                throw std::logic_error("Task is already completed");
            }
        }

        Dispatch& dispatcher() {
            if (auto* coroutine = std::get_if<CoroutineState>(&state_)) {
                return coroutine->frame.promise().dispatch;
            }
            return std::get<CallbackState>(state_).dispatch;
        }

        static void store_result(CallbackResult& result, Outcome&& outcome) noexcept {
            try {
                result.outcome.emplace(std::move(outcome));
            } catch (...) {
                result.outcome.emplace(std::unexpect, std::current_exception());
            }
        }

        static void dispatch_or_run(Dispatch dispatch, Work work) {
            if (dispatch) {
                dispatch(std::move(work));
            } else {
                work();
            }
        }

        static Value take_result(State& state) {
            if (auto* coroutine = std::get_if<CoroutineState>(&state)) {
                return read_result(coroutine->frame.promise().result);
            }
            if (auto* callback = std::get_if<CallbackState>(&state)) {
                return read_result(callback->result->outcome);
            }
            throw std::logic_error("Task is empty");
        }

        static Value read_result(std::optional<Outcome>& outcome) {
            if (!outcome) {
                throw std::logic_error("Task result is not ready");
            }
            auto& result = *outcome;
            if (!result) {
                std::rethrow_exception(result.error());
            }
            return *std::move(result);
        }

        State state_;
    };
}
