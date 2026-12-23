// The gate's cross-thread half: a ring from any worker is answered on the thread that
// opened the doorbell, never on the worker (the 2026-12-23 crash while loading).

#include <gtest/gtest.h>

#include "Python/GateDoorbell.hpp"

#include <atomic>
#include <thread>
#include <vector>

namespace {

std::atomic<int> g_rung { 0 }, g_elsewhere { 0 };
DWORD g_owner = 0;

void OnRing ()
{
    ++g_rung;
    if (::GetCurrentThreadId () != g_owner)
        ++g_elsewhere;
}

void Pump ()
{
    MSG message = {};
    while (::PeekMessageW (&message, nullptr, 0, 0, PM_REMOVE))
        ::DispatchMessageW (&message);
}

struct GateDoorbellTest : ::testing::Test {
    void SetUp () override
    {
        g_rung = 0;
        g_elsewhere = 0;
        g_owner = ::GetCurrentThreadId ();
        ASSERT_TRUE (bell.Open (&OnRing));
    }
    void TearDown () override
    {
        bell.Close ();
    }
    evp::GateDoorbell bell;
};

} // namespace

TEST_F (GateDoorbellTest, EveryWorkersRingIsAnsweredOnTheOwningThread)
{
    std::atomic<int> refused { 0 };
    std::vector<std::thread> workers;
    for (int w = 0; w < 8; ++w)
        workers.emplace_back ([&] {
            for (int i = 0; i < 200; ++i)
                if (!bell.Ring ())
                    ++refused;
        });
    for (std::thread& worker : workers)
        worker.join ();
    EXPECT_EQ (g_rung, 0); // nothing ran on a worker
    Pump ();
    EXPECT_EQ (refused, 0);
    EXPECT_EQ (g_rung, 1600);
    EXPECT_EQ (g_elsewhere, 0);
}

TEST_F (GateDoorbellTest, AClosedDoorbellRefusesAndAnswersNothingLate)
{
    ASSERT_TRUE (bell.Ring ());
    bell.Close ();
    EXPECT_FALSE (bell.Ring ());
    Pump ();
    EXPECT_EQ (g_rung, 0);
    ASSERT_TRUE (bell.Open (&OnRing)); // a reloaded add-on opens it again
    EXPECT_TRUE (bell.Ring ());
    Pump ();
    EXPECT_EQ (g_rung, 1);
}
