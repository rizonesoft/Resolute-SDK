// Deterministic normal-motion default for Catch2 test runs.
//
// Headless Windows Server CI runners report SPI_GETCLIENTAREAANIMATION == FALSE,
// which flips rui::AnimationManager into reduced-motion mode unless overridden.
// Installing the default via a Catch2 listener keeps tests/main.cpp free of
// ResoluteUI headers (preserving its standalone compilation test) and ensures
// every test case starts with animations enabled; dedicated reduced-motion tests
// override the hook explicitly inside their own body.

#include <catch2/reporters/catch_reporter_event_listener.hpp>
#include <catch2/reporters/catch_reporter_registrars.hpp>

#include <resolute/animation.h>

namespace {

class MotionDefaultListener : public Catch::EventListenerBase {
public:
    using Catch::EventListenerBase::EventListenerBase;

    void testRunStarting(const Catch::TestRunInfo&) override {
        rui::AnimationManager::SetReducedMotionQueryHook([]() { return false; });
    }

    void testCaseStarting(const Catch::TestCaseInfo&) override {
        rui::AnimationManager::SetReducedMotionQueryHook([]() { return false; });
    }
};

}  // namespace

CATCH_REGISTER_LISTENER(MotionDefaultListener)
