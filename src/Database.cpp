#include <cpppg/Database.h>
#include <boost/asio/thread_pool.hpp>
#include <boost/asio/post.hpp>
#include <stdexcept>
#include <utility>

namespace db {
    struct Database::Impl {
        Impl(ConnectionPool& conn_pool, std::size_t thread_count)
            : conn_pool(conn_pool), pool(thread_count) {}

        ConnectionPool& conn_pool;
        boost::asio::thread_pool pool;
    };

    Database::Database(ConnectionPool& conn_pool, std::size_t thread_count) {
        if (thread_count == 0) {
            throw std::invalid_argument("Database requires at least one worker thread");
        }
        impl_ = std::make_unique<Impl>(conn_pool, thread_count);
    }

    Database::~Database() {
        impl_->pool.join();
    }

    void Database::post(std::move_only_function<void()> task) {
        boost::asio::post(impl_->pool, std::move(task));
    }

    void Database::execute(std::move_only_function<void(Transaction&)> fn) {
        auto connection = impl_->conn_pool.acquire();
        Transaction tx(connection);
        fn(tx);
        tx.commit();
    }
}
