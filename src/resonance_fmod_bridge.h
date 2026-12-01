#ifndef RESONANCE_FMOD_BRIDGE_H
#define RESONANCE_FMOD_BRIDGE_H

#include <cstdint>
#include <godot_cpp/classes/object.hpp>
#include <godot_cpp/core/class_db.hpp>
#include <phonon.h>

namespace godot {

/// Bridges ResonanceServer's Steam Audio state (IPLContext, IPLHRTF, IPLSimulationSettings, reverb source)
/// to an already-loaded phonon_fmod plugin owned by fmod-gdextension via non-owning dynamic symbol lookup.
class ResonanceFMODBridge : public Object {
    GDCLASS(ResonanceFMODBridge, Object)

  public:
    ResonanceFMODBridge() = default;
    ~ResonanceFMODBridge();

    ResonanceFMODBridge(const ResonanceFMODBridge&) = delete;
    ResonanceFMODBridge(ResonanceFMODBridge&&) = delete;

    /// Primary GDScript API.
    bool init_fmod_bridge();
    void terminate_fmod_bridge();
    bool is_fmod_bridge_active() const;
    bool sync_reverb_source();

    /// Upstream-compatible aliases for ResonanceFMODBridgeScript / ResonanceRuntime.
    bool init_bridge();
    void shutdown_bridge();
    /// After a ResonanceServer reinit: terminates and re-initializes against the new IPLContext.
    bool rebind_after_reinit();
    bool is_bridge_loaded() const;
    bool is_bridge_initialized() const;

    int32_t add_fmod_source(int32_t resonance_source_handle);
    void remove_fmod_source(int32_t fmod_handle);

    /// Internal C++ helpers for ResonanceFMODSource (process-wide non-owning bridge state).
    static int32_t add_source(IPLSource source);
    static void remove_source(int32_t handle);
    static bool is_bridge_active_static();
    static bool is_bridge_loaded_static();

  private:
    bool owns_session_ = false;

    static void ipl_context_cleanup_callback(void* userdata);
    static void _bind_methods();
};

} // namespace godot

#endif // RESONANCE_FMOD_BRIDGE_H
