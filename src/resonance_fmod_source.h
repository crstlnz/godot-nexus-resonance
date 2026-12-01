#ifndef RESONANCE_FMOD_SOURCE_H
#define RESONANCE_FMOD_SOURCE_H

#include <cstdint>
#include <godot_cpp/classes/node3d.hpp>
#include <limits>

namespace godot {

class ResonanceServer;

/// Lightweight Steam Audio simulation source for FMOD (no Godot AudioStreamPlayer3D).
/// Registers an IPLSource via ResonanceServer's source_manager and exposes its phonon_fmod
/// handle via get_fmod_handle() for FMOD's Steam Audio Spatializer DSP ("Simulation Outputs Handle").
class ResonanceFMODSource : public Node3D {
    GDCLASS(ResonanceFMODSource, Node3D)

  private:
    bool auto_register_ = true;
    bool auto_register_suppressed_ = false;

    bool enable_occlusion_ = true;
    bool enable_transmission_ = true;
    bool enable_reflections_ = false;
    bool enable_pathing_ = false;
    /// -1 = Use Global (ResonanceServer), 0 = Raycast, 1 = Volumetric.
    int occlusion_type_ = -1;
    float occlusion_radius_ = 1.0f;
    int occlusion_samples_ = 64;
    bool air_absorption_enabled_ = true;
    bool directivity_enabled_ = false;
    float directivity_weight_ = 0.0f;
    float directivity_power_ = 1.0f;

    int32_t resonance_handle_ = -1;
    uint32_t source_lifecycle_epoch_ = 0;
    int32_t fmod_handle_ = -1;
    bool params_dirty_ = false;

    Vector3 last_sync_pos_{
        std::numeric_limits<float>::infinity(),
        std::numeric_limits<float>::infinity(),
        std::numeric_limits<float>::infinity()};
    Vector3 last_sync_forward_{
        std::numeric_limits<float>::infinity(),
        std::numeric_limits<float>::infinity(),
        std::numeric_limits<float>::infinity()};
    Vector3 last_sync_up_{
        std::numeric_limits<float>::infinity(),
        std::numeric_limits<float>::infinity(),
        std::numeric_limits<float>::infinity()};

    static bool editor_hint();
    void invalidate_sync_pose();
    void sync_source_inputs(ResonanceServer* srv, const Transform3D& world_xform);
    void release_handles();

  protected:
    static void _bind_methods();

  public:
    ResonanceFMODSource() = default;
    ~ResonanceFMODSource();

    void _enter_tree() override;
    void _exit_tree() override;
    void _process(double delta) override;

    bool register_source();
    void unregister_source();
    void invalidate_handles_after_engine_reinit();
    void reload_source_after_reinit();

    int32_t get_fmod_handle() const { return fmod_handle_; }
    int32_t get_resonance_handle() const { return resonance_handle_; }
    bool is_registered() const { return resonance_handle_ >= 0 && fmod_handle_ >= 0; }

    void set_auto_register(bool p_enabled);
    bool is_auto_register() const { return auto_register_; }

    void set_enable_occlusion(bool p_enabled);
    bool is_enable_occlusion() const { return enable_occlusion_; }

    void set_enable_transmission(bool p_enabled);
    bool is_enable_transmission() const { return enable_transmission_; }

    void set_enable_reflections(bool p_enabled);
    bool is_enable_reflections() const { return enable_reflections_; }

    void set_enable_pathing(bool p_enabled);
    bool is_enable_pathing() const { return enable_pathing_; }

    void set_occlusion_type(int p_type);
    int get_occlusion_type() const { return occlusion_type_; }

    void set_occlusion_radius(float p_radius);
    float get_occlusion_radius() const { return occlusion_radius_; }

    void set_occlusion_samples(int p_samples);
    int get_occlusion_samples() const { return occlusion_samples_; }

    void set_air_absorption_enabled(bool p_enabled);
    bool is_air_absorption_enabled() const { return air_absorption_enabled_; }

    void set_directivity_enabled(bool p_enabled);
    bool is_directivity_enabled() const { return directivity_enabled_; }

    void set_directivity_weight(float p_weight);
    float get_directivity_weight() const { return directivity_weight_; }

    void set_directivity_power(float p_power);
    float get_directivity_power() const { return directivity_power_; }
};

} // namespace godot

#endif // RESONANCE_FMOD_SOURCE_H
