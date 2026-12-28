#ifndef OPENDIGITIZER_TEST_RUN_UNTIL_HPP
#define OPENDIGITIZER_TEST_RUN_UNTIL_HPP

#include <gnuradio-4.0/Graph.hpp>
#include <gnuradio-4.0/Scheduler.hpp>

#include <boost/ut.hpp>

#include <chrono>
#include <thread>
#include <utility>

namespace gr::od::test {

/// runs `graph` on `scheduler` until `done` holds or 10 s passed; the graph's blocks live as long as `scheduler`
template<typename Done>
void runUntil(gr::scheduler::Simple<>& scheduler, gr::Graph graph, Done done) {
    using namespace boost::ut;
    expect(scheduler.exchange(std::move(graph)).has_value() >> fatal);
    std::thread running([&scheduler] { std::ignore = scheduler.runAndWait(); });
    const auto  deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (!done() && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    scheduler.requestStop();
    running.join();
}

} // namespace gr::od::test

#endif // OPENDIGITIZER_TEST_RUN_UNTIL_HPP
