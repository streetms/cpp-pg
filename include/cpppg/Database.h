#pragma once

#include "ConnectionPool.h"
#include "Task.h"
#include "Transaction.h"

#include <cstddef>
#include <exception>
#include <expected>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <type_traits>
#include <utility>

using ulid = std::string;

namespace db {
    class Database {
    public:
        // conn_pool must outlive this object. At least one worker is required.
        Database(ConnectionPool& conn_pool, std::size_t thread_count);
        // Waits for queued operations and their completion handlers.
        ~Database();

        Database(const Database&) = delete;
        Database& operator=(const Database&) = delete;
        Database(Database&&) = delete;
        Database& operator=(Database&&) = delete;

        // Lazy task. Starts on co_await or start().
        // Database and its connection pool must outlive the submitted work.
        template<typename Func>
        auto async_run(Func fn) -> Task<std::invoke_result_t<Func&, Transaction&>> {
            using Value = std::invoke_result_t<Func&, Transaction&>;
            return Task<Value>{[this, fn = std::move(fn)](auto completion) mutable {
                async_run(std::move(fn), std::move(completion));
            }};
        }

        // completion receives expected<Value, exception_ptr> on a worker thread,
        // after the transaction has committed or rolled back and released its connection.
        // It must not throw or destroy this Database.
        template<typename Func, typename Completion>
        void async_run(Func fn, Completion completion) {
            using Value = std::invoke_result_t<Func&, Transaction&>;
            static_assert(std::is_void_v<Value> ||
                          (!std::is_reference_v<Value> && std::is_move_constructible_v<Value>));

            post([this, fn = std::move(fn), completion = std::move(completion)]() mutable {
                auto result = [&]() -> std::expected<Value, std::exception_ptr> {
                    try {
                        if constexpr (std::is_void_v<Value>) {
                            execute([&](Transaction& tx) { std::invoke(fn, tx); });
                            return {};
                        } else {
                            std::optional<Value> value;
                            execute([&](Transaction& tx) {
                                value.emplace(std::invoke(fn, tx));
                            });
                            return std::move(*value);
                        }
                    } catch (...) {
                        return std::unexpected(std::current_exception());
                    }
                }();
                std::invoke(completion, std::move(result));
            });
        }

    private:
        void post(std::move_only_function<void()> task);
        void execute(std::move_only_function<void(Transaction&)> fn);

        struct Impl;
        std::unique_ptr<Impl> impl_;
    };
}
