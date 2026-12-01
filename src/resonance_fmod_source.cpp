#include "resonance_fmod_source.h"
#include "resonance_constants.h"
#include "resonance_fmod_bridge.h"
#include "resonance_fmod_source_sync_policy.h"
#include "resonance_server.h"
#include "resonance_source_handle_policy.h"
#include <godot_cpp/classes/engine.hpp>
#include <godot_cpp/core/class_db.hpp>
#include <limits>

namespace godot {

namespace {
constexpr float kFmodSourcePosEpsSq = 1e-4f * 1e-4f;
constexpr float kFmodSourceOrientEpsSq = 1e-4f * 1e-4f;
} // namespace

bool ResonanceFMODSource::editor_hint() {
    Engine* eng = Engine::get_singleton();
    return eng && eng->is_editor_hint();
}

ResonanceFMODSource::~ResonanceFMODSource() {
    release_handles();
}

void ResonanceFMODSource::invalidate_sync_pose() {
    last_sync_pos_ = Vector3(
        std::numeric_limits<float>::infinity(),
        std::numeric_limits<float>::infinity(),
        std::numeric_limits<float>::infinity());
    last_sync_forward_ = last_sync_pos_;
    last_sync_up_ = last_sync_pos_;
}

void ResonanceFMODSource::sync_source_inputs(ResonanceServer* srv, const Transform3D& world_xform) {
    if (!srv || resonance_handle_ < 0 || !srv->is_initialized())
        return;

    // Zero-allocation stack POD struct passed to ResonanceServer.
    ResonanceServer::SourceUpdateParams params;
    params.position = world_xform.origin;
    params.radius = occlusion_radius_;
    params.source_forward = -world_xform.basis.get_column(2);
    params.source_up = world_xform.basis.get_column(1);
    params.directivity_weight = directivity_enabled_ ? directivity_weight_ : 0.0f;
    params.directivity_power = directivity_enabled_ ? directivity_power_ : 1.0f;
    params.air_absorption_enabled = air_absorption_enabled_;
    params.occlusion_samples = occlusion_samples_;
    params.num_transmission_rays = srv->get_max_transmission_surfaces();
    params.baked_data_variation = -1; // Realtime reflections when enable_reflections_ is true.
    params.baked_endpoint_center = world_xform.origin;
    params.baked_endpoint_radius = resonance::kBakedEndpointRadius;
    params.reflections_enabled_override = enable_reflections_ ? 1 : 0;
    params.pathing_enabled_override = enable_pathing_ ? 1 : 0;
    params.occlusion_type_override = occlusion_type_;
    params.simulation_occlusion_enabled = enable_occlusion_;
    params.simulation_transmission_enabled = enable_transmission_;
    params.simulation_active = true;

    if (resonance::fmod_source_sync_should_enqueue_on_try_update_failure(
            srv->try_update_source(resonance_handle_, params))) {
        srv->enqueue_source_update(resonance_handle_, params);
    }
}

void ResonanceFMODSource::release_handles() {
    if (fmod_handle_ >= 0) {
        ResonanceFMODBridge::remove_source(fmod_handle_);
        fmod_handle_ = -1;
    }

    ResonanceServer* srv = ResonanceServer::get_singleton();
    if (resonance_handle_ >= 0 && srv && srv->is_initialized() && !ResonanceServer::is_shutting_down() &&
        resonance::source_handle_matches_lifecycle_epoch(resonance_handle_, source_lifecycle_epoch_,
                                                         srv->get_source_lifecycle_epoch())) {
        srv->destroy_source_handle(resonance_handle_);
    }

    resonance_handle_ = -1;
    source_lifecycle_epoch_ = 0;
    params_dirty_ = false;
    invalidate_sync_pose();
}

void ResonanceFMODSource::_enter_tree() {
    add_to_group("resonance_fmod_source");
    set_process_priority(resonance::kResonancePlayerProcessPriority);
    auto_register_suppressed_ = false;
    if (editor_hint()) {
        set_process(false);
        return;
    }
    set_process(true);
    if (auto_register_) {
        register_source();
    }
}

void ResonanceFMODSource::_exit_tree() {
    unregister_source();
}

void ResonanceFMODSource::_process(double /*delta*/) {
    if (editor_hint())
        return;

    ResonanceServer* srv = ResonanceServer::get_singleton();
    if (!srv || !srv->is_initialized() || ResonanceServer::is_shutting_down()) {
        if (resonance_handle_ >= 0 || fmod_handle_ >= 0)
            invalidate_handles_after_engine_reinit();
        return;
    }

    if (resonance_handle_ >= 0 &&
        !resonance::source_handle_matches_lifecycle_epoch(resonance_handle_, source_lifecycle_epoch_,
                                                          srv->get_source_lifecycle_epoch())) {
        invalidate_handles_after_engine_reinit();
    }

    if (!is_registered()) {
        if (auto_register_ && !auto_register_suppressed_ && ResonanceFMODBridge::is_bridge_active_static()) {
            register_source();
        }
        return;
    }

    if (!ResonanceFMODBridge::is_bridge_active_static())
        return;

    const Transform3D xf = get_global_transform();
    const Vector3 forward = -xf.basis.get_column(2);
    const Vector3 up = xf.basis.get_column(1);
    const bool pos_same = last_sync_pos_.distance_squared_to(xf.origin) < kFmodSourcePosEpsSq;
    const bool fwd_same = last_sync_forward_.distance_squared_to(forward) < kFmodSourceOrientEpsSq;
    const bool up_same = last_sync_up_.distance_squared_to(up) < kFmodSourceOrientEpsSq;
    if (!params_dirty_ && pos_same && fwd_same && up_same)
        return;

    last_sync_pos_ = xf.origin;
    last_sync_forward_ = forward;
    last_sync_up_ = up;
    params_dirty_ = false;
    sync_source_inputs(srv, xf);
}

bool ResonanceFMODSource::register_source() {
    auto_register_suppressed_ = false;
    if (editor_hint() || !is_inside_tree())
        return false;
    if (is_registered())
        return true;

    ResonanceServer* srv = ResonanceServer::get_singleton();
    if (!srv || !srv->is_initialized() || ResonanceServer::is_shutting_down())
        return false;
    if (!ResonanceFMODBridge::is_bridge_active_static())
        return false;

    const int pathing_override = enable_pathing_ ? 1 : 0;
    resonance_handle_ = srv->create_source_handle(get_global_position(), occlusion_radius_, get_path(), pathing_override);
    if (resonance_handle_ < 0)
        return false;
    source_lifecycle_epoch_ = srv->get_source_lifecycle_epoch();

    IPLSource ipl_src = srv->get_source_from_handle(resonance_handle_);
    if (!ipl_src) {
        if (resonance::source_handle_matches_lifecycle_epoch(resonance_handle_, source_lifecycle_epoch_,
                                                             srv->get_source_lifecycle_epoch())) {
            srv->destroy_source_handle(resonance_handle_);
        }
        resonance_handle_ = -1;
        source_lifecycle_epoch_ = 0;
        return false;
    }

    fmod_handle_ = ResonanceFMODBridge::add_source(ipl_src);
    iplSourceRelease(&ipl_src);
    if (fmod_handle_ < 0) {
        if (resonance::source_handle_matches_lifecycle_epoch(resonance_handle_, source_lifecycle_epoch_,
                                                             srv->get_source_lifecycle_epoch())) {
            srv->destroy_source_handle(resonance_handle_);
        }
        resonance_handle_ = -1;
        source_lifecycle_epoch_ = 0;
        invalidate_sync_pose();
        return false;
    }

    const Transform3D xf = get_global_transform();
    last_sync_pos_ = xf.origin;
    last_sync_forward_ = -xf.basis.get_column(2);
    last_sync_up_ = xf.basis.get_column(1);
    params_dirty_ = false;
    sync_source_inputs(srv, xf);
    return true;
}

void ResonanceFMODSource::unregister_source() {
    auto_register_suppressed_ = true;
    release_handles();
}

void ResonanceFMODSource::invalidate_handles_after_engine_reinit() {
    fmod_handle_ = -1;
    resonance_handle_ = -1;
    source_lifecycle_epoch_ = 0;
    params_dirty_ = false;
    invalidate_sync_pose();
}

void ResonanceFMODSource::reload_source_after_reinit() {
    if (editor_hint())
        return;
    invalidate_handles_after_engine_reinit();
    if (auto_register_ && !auto_register_suppressed_)
        register_source();
}

void ResonanceFMODSource::set_auto_register(bool p_enabled) {
    auto_register_ = p_enabled;
}

void ResonanceFMODSource::set_enable_occlusion(bool p_enabled) {
    if (enable_occlusion_ != p_enabled) {
        enable_occlusion_ = p_enabled;
        params_dirty_ = true;
    }
}

void ResonanceFMODSource::set_enable_transmission(bool p_enabled) {
    if (enable_transmission_ != p_enabled) {
        enable_transmission_ = p_enabled;
        params_dirty_ = true;
    }
}

void ResonanceFMODSource::set_enable_reflections(bool p_enabled) {
    if (enable_reflections_ != p_enabled) {
        enable_reflections_ = p_enabled;
        params_dirty_ = true;
    }
}

void ResonanceFMODSource::set_enable_pathing(bool p_enabled) {
    if (enable_pathing_ != p_enabled) {
        enable_pathing_ = p_enabled;
        params_dirty_ = true;
    }
}

void ResonanceFMODSource::set_occlusion_type(int p_type) {
    int clamped = p_type;
    if (clamped < -1 || clamped > 1)
        clamped = -1;
    if (occlusion_type_ != clamped) {
        occlusion_type_ = clamped;
        params_dirty_ = true;
    }
}

void ResonanceFMODSource::set_occlusion_radius(float p_radius) {
    float clamped = (p_radius < 0.01f) ? 0.01f : p_radius;
    if (occlusion_radius_ != clamped) {
        occlusion_radius_ = clamped;
        params_dirty_ = true;
    }
}

void ResonanceFMODSource::set_occlusion_samples(int p_samples) {
    int clamped = CLAMP(p_samples, 1, resonance::kMaxOcclusionSamplesUserMax);
    if (occlusion_samples_ != clamped) {
        occlusion_samples_ = clamped;
        params_dirty_ = true;
    }
}

void ResonanceFMODSource::set_air_absorption_enabled(bool p_enabled) {
    if (air_absorption_enabled_ != p_enabled) {
        air_absorption_enabled_ = p_enabled;
        params_dirty_ = true;
    }
}

void ResonanceFMODSource::set_directivity_enabled(bool p_enabled) {
    if (directivity_enabled_ != p_enabled) {
        directivity_enabled_ = p_enabled;
        params_dirty_ = true;
    }
}

void ResonanceFMODSource::set_directivity_weight(float p_weight) {
    float clamped = CLAMP(p_weight, 0.0f, 1.0f);
    if (directivity_weight_ != clamped) {
        directivity_weight_ = clamped;
        params_dirty_ = true;
    }
}

void ResonanceFMODSource::set_directivity_power(float p_power) {
    float clamped = CLAMP(p_power, 0.0f, 4.0f);
    if (directivity_power_ != clamped) {
        directivity_power_ = clamped;
        params_dirty_ = true;
    }
}

void ResonanceFMODSource::_bind_methods() {
    ClassDB::bind_method(D_METHOD("register_source"), &ResonanceFMODSource::register_source);
    ClassDB::bind_method(D_METHOD("unregister_source"), &ResonanceFMODSource::unregister_source);
    ClassDB::bind_method(D_METHOD("get_fmod_handle"), &ResonanceFMODSource::get_fmod_handle);
    ClassDB::bind_method(D_METHOD("get_resonance_handle"), &ResonanceFMODSource::get_resonance_handle);
    ClassDB::bind_method(D_METHOD("is_registered"), &ResonanceFMODSource::is_registered);
    ClassDB::bind_method(D_METHOD("invalidate_handles_after_engine_reinit"),
                         &ResonanceFMODSource::invalidate_handles_after_engine_reinit);
    ClassDB::bind_method(D_METHOD("reload_source_after_reinit"), &ResonanceFMODSource::reload_source_after_reinit);

    ClassDB::bind_method(D_METHOD("set_auto_register", "enabled"), &ResonanceFMODSource::set_auto_register);
    ClassDB::bind_method(D_METHOD("is_auto_register"), &ResonanceFMODSource::is_auto_register);
    ClassDB::bind_method(D_METHOD("set_enable_occlusion", "enabled"), &ResonanceFMODSource::set_enable_occlusion);
    ClassDB::bind_method(D_METHOD("is_enable_occlusion"), &ResonanceFMODSource::is_enable_occlusion);
    ClassDB::bind_method(D_METHOD("set_enable_transmission", "enabled"), &ResonanceFMODSource::set_enable_transmission);
    ClassDB::bind_method(D_METHOD("is_enable_transmission"), &ResonanceFMODSource::is_enable_transmission);
    ClassDB::bind_method(D_METHOD("set_enable_reflections", "enabled"), &ResonanceFMODSource::set_enable_reflections);
    ClassDB::bind_method(D_METHOD("is_enable_reflections"), &ResonanceFMODSource::is_enable_reflections);
    ClassDB::bind_method(D_METHOD("set_enable_pathing", "enabled"), &ResonanceFMODSource::set_enable_pathing);
    ClassDB::bind_method(D_METHOD("is_enable_pathing"), &ResonanceFMODSource::is_enable_pathing);
    ClassDB::bind_method(D_METHOD("set_occlusion_type", "type"), &ResonanceFMODSource::set_occlusion_type);
    ClassDB::bind_method(D_METHOD("get_occlusion_type"), &ResonanceFMODSource::get_occlusion_type);
    ClassDB::bind_method(D_METHOD("set_occlusion_radius", "radius"), &ResonanceFMODSource::set_occlusion_radius);
    ClassDB::bind_method(D_METHOD("get_occlusion_radius"), &ResonanceFMODSource::get_occlusion_radius);
    ClassDB::bind_method(D_METHOD("set_occlusion_samples", "samples"), &ResonanceFMODSource::set_occlusion_samples);
    ClassDB::bind_method(D_METHOD("get_occlusion_samples"), &ResonanceFMODSource::get_occlusion_samples);
    ClassDB::bind_method(D_METHOD("set_air_absorption_enabled", "enabled"), &ResonanceFMODSource::set_air_absorption_enabled);
    ClassDB::bind_method(D_METHOD("is_air_absorption_enabled"), &ResonanceFMODSource::is_air_absorption_enabled);
    ClassDB::bind_method(D_METHOD("set_directivity_enabled", "enabled"), &ResonanceFMODSource::set_directivity_enabled);
    ClassDB::bind_method(D_METHOD("is_directivity_enabled"), &ResonanceFMODSource::is_directivity_enabled);
    ClassDB::bind_method(D_METHOD("set_directivity_weight", "weight"), &ResonanceFMODSource::set_directivity_weight);
    ClassDB::bind_method(D_METHOD("get_directivity_weight"), &ResonanceFMODSource::get_directivity_weight);
    ClassDB::bind_method(D_METHOD("set_directivity_power", "power"), &ResonanceFMODSource::set_directivity_power);
    ClassDB::bind_method(D_METHOD("get_directivity_power"), &ResonanceFMODSource::get_directivity_power);

    ADD_PROPERTY(PropertyInfo(Variant::BOOL, "auto_register"), "set_auto_register", "is_auto_register");
    ADD_GROUP("Simulation", "");
    ADD_PROPERTY(PropertyInfo(Variant::BOOL, "enable_occlusion"), "set_enable_occlusion", "is_enable_occlusion");
    ADD_PROPERTY(PropertyInfo(Variant::BOOL, "enable_transmission"), "set_enable_transmission", "is_enable_transmission");
    ADD_PROPERTY(PropertyInfo(Variant::BOOL, "enable_reflections"), "set_enable_reflections", "is_enable_reflections");
    ADD_PROPERTY(PropertyInfo(Variant::BOOL, "enable_pathing"), "set_enable_pathing", "is_enable_pathing");
    ADD_PROPERTY(PropertyInfo(Variant::INT, "occlusion_type", PROPERTY_HINT_ENUM, "Use Global:-1,Raycast:0,Volumetric:1"),
                 "set_occlusion_type", "get_occlusion_type");
    ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "occlusion_radius", PROPERTY_HINT_RANGE, "0.1,10.0,0.1,or_greater"),
                 "set_occlusion_radius", "get_occlusion_radius");
    ADD_PROPERTY(PropertyInfo(Variant::INT, "occlusion_samples", PROPERTY_HINT_RANGE, "1,128,1"),
                 "set_occlusion_samples", "get_occlusion_samples");
    ADD_PROPERTY(PropertyInfo(Variant::BOOL, "air_absorption_enabled"), "set_air_absorption_enabled",
                 "is_air_absorption_enabled");
    ADD_GROUP("Directivity", "");
    ADD_PROPERTY(PropertyInfo(Variant::BOOL, "directivity_enabled"), "set_directivity_enabled",
                 "is_directivity_enabled");
    ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "directivity_weight", PROPERTY_HINT_RANGE, "0.0,1.0,0.01"),
                 "set_directivity_weight", "get_directivity_weight");
    ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "directivity_power", PROPERTY_HINT_RANGE, "0.0,4.0,0.1"),
                 "set_directivity_power", "get_directivity_power");
}

} // namespace godot
