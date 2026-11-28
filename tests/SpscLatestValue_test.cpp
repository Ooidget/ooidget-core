#include "SpscLatestValue.h"
#include "VectorPathSet.h"
#include <catch2/catch_test_macros.hpp>
#include <thread>

TEST_CASE("Latest value publication preserves the borrowed consumer buffer", "[latest-value]")
{
    ooidget::SpscLatestValue<unsigned> exchange;
    CHECK(exchange.current() == 0);
    CHECK_FALSE(exchange.consume());
    exchange.publish(1);
    REQUIRE(exchange.consume());
    const auto& held = exchange.current();
    for (unsigned i = 2; i <= 100; ++i) exchange.publish(i);
    CHECK(held == 1);
    REQUIRE(exchange.consume());
    CHECK(exchange.current() == 100);
    CHECK_FALSE(exchange.consume());
}

TEST_CASE("Latest value transfers complete monotonically ordered payloads across threads", "[latest-value]")
{
    struct Payload {
        unsigned generation = 0;
        std::array<unsigned, 64> words{};
    };
    ooidget::SpscLatestValue<Payload> exchange;
    std::atomic<bool> done = false;
    bool valid = true;
    unsigned previous = 0;
    std::thread writer([&] {
        for (unsigned i = 1; i <= 100000; ++i) {
            Payload p;
            p.generation = i;
            for (unsigned j = 0; j < p.words.size(); ++j) p.words[j] = i ^ j;
            exchange.publish(p);
        }
        done.store(true, std::memory_order_release);
    });
    const auto inspect = [&] {
        const auto& p = exchange.current();
        valid &= p.generation >= previous;
        previous = p.generation;
        for (unsigned j = 0; j < p.words.size(); ++j) valid &= p.words[j] == (p.generation ^ j);
    };
    while (!done.load(std::memory_order_acquire))
        if (exchange.consume()) inspect();
    if (exchange.consume()) inspect();
    writer.join();
    CHECK(valid);
    CHECK(previous == 100000);
}

TEST_CASE("Prepared path collection can be published without source ownership", "[latest-value]")
{
    using Bank = ooidget::vector_path::PreparedPathSet<8>;
    ooidget::SpscLatestValue<Bank> exchange;
    const auto empty = Bank::prepare(nullptr);
    REQUIRE(empty);
    exchange.publish(*empty);
    REQUIRE(exchange.consume());
    CHECK(exchange.current().empty());
    CHECK_FALSE(exchange.current().evaluate(0, .5));
    nlohmann::json nodes = nlohmann::json::array();
    for (int i = 0; i < 2; ++i) nodes.push_back({ { "id", std::to_string(i) }, { "x", i }, { "y", .25 }, { "inX", 0 }, { "inY", 0 }, { "outX", 0 }, { "outY", 0 } });
    ooidget::vector_path::PathSet<8> document;
    REQUIRE(document.set(7, { { "version", 1 }, { "closed", false }, { "nodes", nodes } }));
    auto prepared = Bank::prepare(document.document());
    REQUIRE(prepared);
    exchange.publish(*prepared);
    prepared.reset();
    REQUIRE(exchange.consume());
    const auto& held = exchange.current();
    REQUIRE(held.evaluate(7, .5));
    CHECK(held.evaluate(7, .5)->position.y == .25);
    exchange.publish(*empty);
    CHECK(held.evaluate(7, .5)->position.y == .25);
    REQUIRE(exchange.consume());
    CHECK(exchange.current().empty());
}
