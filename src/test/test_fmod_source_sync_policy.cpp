#include "../lib/catch2/single_include/catch2/catch.hpp"
#include "../resonance_fmod_source_sync_policy.h"
#include "../resonance_phonon_worker_policy.h"

using namespace resonance;

TEST_CASE("fmod source sync enqueues when try_update fails", "[fmod][sources]") {
    REQUIRE(fmod_source_sync_should_enqueue_on_try_update_failure(false));
    REQUIRE_FALSE(fmod_source_sync_should_enqueue_on_try_update_failure(true));
}

TEST_CASE("phonon worker tick stays active when fmod_bridge_active is set", "[fmod][phonon_worker]") {
    PhononWorkerTickInputs in{};
    in.run_direct_scheduled = true;
    in.any_direct_outputs = false;
    in.fmod_bridge_active = false;
    REQUIRE_FALSE(phonon_worker_tick_has_work(in));

    in.fmod_bridge_active = true;
    REQUIRE(phonon_worker_tick_has_work(in));
}
