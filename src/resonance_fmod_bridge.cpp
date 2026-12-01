#include "resonance_fmod_bridge.h"
#include "resonance_constants.h"
#include "resonance_server.h"
#include <atomic>
#include <godot_cpp/core/class_db.hpp>
#include <godot_cpp/core/error_macros.hpp>
#include <godot_cpp/variant/utility_functions.hpp>
#include <mutex>
#include <string>

#if defined(_WIN32) || defined(_WIN64)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace godot {

namespace {

using FnIplFMODGetVersion = void(IPLCALL*)(unsigned int* major, unsigned int* minor, unsigned int* patch);
using FnIplFMODInitialize = void(IPLCALL*)(IPLContext context);
using FnIplFMODTerminate = void(IPLCALL*)();
using FnIplFMODSetHRTF = void(IPLCALL*)(IPLHRTF hrtf);
using FnIplFMODSetSimulationSettings = void(IPLCALL*)(IPLSimulationSettings simulationSettings);
using FnIplFMODSetReverbSource = void(IPLCALL*)(IPLSource reverbSource);
using FnIplFMODAddSource = IPLint32(IPLCALL*)(IPLSource source);
using FnIplFMODRemoveSource = void(IPLCALL*)(IPLint32 handle);

struct FMODBridgeState {
    std::mutex mutex;
    std::atomic<bool> active{false};
    std::atomic<bool> symbols_loaded{false};

    void* module_handle = nullptr; // Non-owning handle to phonon_fmod loaded by fmod-gdextension.
    IPLContext bound_context = nullptr;

    FnIplFMODGetVersion fn_get_version = nullptr;
    FnIplFMODInitialize fn_initialize = nullptr;
    FnIplFMODTerminate fn_terminate = nullptr;
    FnIplFMODSetHRTF fn_set_hrtf = nullptr;
    FnIplFMODSetSimulationSettings fn_set_simulation_settings = nullptr;
    FnIplFMODSetReverbSource fn_set_reverb_source = nullptr;
    FnIplFMODAddSource fn_add_source = nullptr;
    FnIplFMODRemoveSource fn_remove_source = nullptr;
};

FMODBridgeState& bridge_state() {
    static FMODBridgeState s_state;
    return s_state;
}

void* resolve_symbol(void* module_handle, const char* name) {
    if (!module_handle || !name)
        return nullptr;
#if defined(_WIN32) || defined(_WIN64)
    return reinterpret_cast<void*>(GetProcAddress(static_cast<HMODULE>(module_handle), name));
#else
    return dlsym(module_handle, name);
#endif
}

void clear_symbol_table_locked(FMODBridgeState& state) {
    state.module_handle = nullptr;
    state.symbols_loaded.store(false, std::memory_order_release);
    state.fn_get_version = nullptr;
    state.fn_initialize = nullptr;
    state.fn_terminate = nullptr;
    state.fn_set_hrtf = nullptr;
    state.fn_set_simulation_settings = nullptr;
    state.fn_set_reverb_source = nullptr;
    state.fn_add_source = nullptr;
    state.fn_remove_source = nullptr;
}

bool load_phonon_fmod_symbols_locked(FMODBridgeState& state) {
    if (state.symbols_loaded.load(std::memory_order_acquire) && state.module_handle != nullptr)
        return true;

    void* handle = nullptr;
#if defined(_WIN32) || defined(_WIN64)
    // Non-owning lookup: fmod-gdextension must have already loaded phonon_fmod.dll into this process.
    handle = static_cast<void*>(GetModuleHandleA("phonon_fmod.dll"));
    if (!handle) {
        ERR_PRINT("ResonanceFMODBridge: phonon_fmod.dll is not loaded in the current process. Ensure fmod-gdextension initializes and loads phonon_fmod.dll before init_fmod_bridge().");
        return false;
    }
#else
    // Non-owning lookup via RTLD_NOLOAD: never loads a second copy from disk.
#if defined(__APPLE__)
    const char* plugin_names[] = {"libphonon_fmod.dylib", "phonon_fmod.dylib", "phonon_fmod", nullptr};
    const char* candidate_dirs[] = {
        resonance::kFmodPluginPathFmodOsx,
        resonance::kFmodPluginPathFmodLib,
        resonance::kFmodPluginPathNexusOsx,
        nullptr};
#else
    const char* plugin_names[] = {"libphonon_fmod.so", "phonon_fmod.so", nullptr};
    const char* candidate_dirs[] = {
        resonance::kFmodPluginPathFmodLinux,
        resonance::kFmodPluginPathFmodLib,
        resonance::kFmodPluginPathNexusLinux,
        nullptr};
#endif
    for (int i = 0; plugin_names[i] != nullptr && !handle; ++i) {
        handle = dlopen(plugin_names[i], RTLD_NOLOAD | RTLD_LAZY);
    }
    for (int d = 0; candidate_dirs[d] != nullptr && !handle; ++d) {
        for (int i = 0; plugin_names[i] != nullptr && !handle; ++i) {
            std::string full = std::string(candidate_dirs[d]) + plugin_names[i];
            handle = dlopen(full.c_str(), RTLD_NOLOAD | RTLD_LAZY);
        }
    }
    if (!handle) {
        ERR_PRINT("ResonanceFMODBridge: phonon_fmod shared library is not loaded in the current process (RTLD_NOLOAD failed). Ensure fmod-gdextension loads phonon_fmod before init_fmod_bridge().");
        return false;
    }
#endif

    state.module_handle = handle;
    state.fn_get_version = reinterpret_cast<FnIplFMODGetVersion>(resolve_symbol(handle, "iplFMODGetVersion"));
    state.fn_initialize = reinterpret_cast<FnIplFMODInitialize>(resolve_symbol(handle, "iplFMODInitialize"));
    state.fn_terminate = reinterpret_cast<FnIplFMODTerminate>(resolve_symbol(handle, "iplFMODTerminate"));
    state.fn_set_hrtf = reinterpret_cast<FnIplFMODSetHRTF>(resolve_symbol(handle, "iplFMODSetHRTF"));
    state.fn_set_simulation_settings = reinterpret_cast<FnIplFMODSetSimulationSettings>(resolve_symbol(handle, "iplFMODSetSimulationSettings"));
    state.fn_set_reverb_source = reinterpret_cast<FnIplFMODSetReverbSource>(resolve_symbol(handle, "iplFMODSetReverbSource"));
    state.fn_add_source = reinterpret_cast<FnIplFMODAddSource>(resolve_symbol(handle, "iplFMODAddSource"));
    state.fn_remove_source = reinterpret_cast<FnIplFMODRemoveSource>(resolve_symbol(handle, "iplFMODRemoveSource"));

    if (!state.fn_initialize || !state.fn_terminate || !state.fn_set_hrtf ||
        !state.fn_set_simulation_settings || !state.fn_set_reverb_source ||
        !state.fn_add_source || !state.fn_remove_source) {
        ERR_PRINT("ResonanceFMODBridge: Failed to resolve required Steam Audio FMOD symbols from loaded phonon_fmod module.");
        clear_symbol_table_locked(state);
        return false;
    }

    state.symbols_loaded.store(true, std::memory_order_release);
    return true;
}

bool validate_fmod_plugin_version(const FMODBridgeState& state) {
    if (!state.fn_get_version) {
        WARN_PRINT("ResonanceFMODBridge: iplFMODGetVersion symbol not exported by phonon_fmod; skipping version check.");
        return true;
    }
    unsigned int major = 0;
    unsigned int minor = 0;
    unsigned int patch = 0;
    state.fn_get_version(&major, &minor, &patch);
    if (major != STEAMAUDIO_VERSION_MAJOR) {
        ERR_PRINT(vformat(
            "ResonanceFMODBridge: Steam Audio major version mismatch! phonon_fmod is %d.%d.%d, ResonanceServer SDK is %d.%d.%d.",
            static_cast<int64_t>(major), static_cast<int64_t>(minor), static_cast<int64_t>(patch),
            static_cast<int64_t>(STEAMAUDIO_VERSION_MAJOR), static_cast<int64_t>(STEAMAUDIO_VERSION_MINOR),
            static_cast<int64_t>(STEAMAUDIO_VERSION_PATCH)));
        return false;
    }
    if (minor != STEAMAUDIO_VERSION_MINOR || patch != STEAMAUDIO_VERSION_PATCH) {
        WARN_PRINT(vformat(
            "ResonanceFMODBridge: Steam Audio version mismatch (phonon_fmod is %d.%d.%d, ResonanceServer SDK is %d.%d.%d).",
            static_cast<int64_t>(major), static_cast<int64_t>(minor), static_cast<int64_t>(patch),
            static_cast<int64_t>(STEAMAUDIO_VERSION_MAJOR), static_cast<int64_t>(STEAMAUDIO_VERSION_MINOR),
            static_cast<int64_t>(STEAMAUDIO_VERSION_PATCH)));
    }
    return true;
}

bool apply_reverb_source_locked(FMODBridgeState& state, ResonanceServer* server) {
    if (!state.fn_set_reverb_source || !server || !server->is_initialized())
        return false;
    server->ensure_fmod_reverb_source();
    const int32_t reverb_handle = server->get_listener_reverb_source_handle();
    if (reverb_handle < 0)
        return false;
    IPLSource reverb_src = server->get_source_from_handle(reverb_handle);
    if (!reverb_src)
        return false;
    state.fn_set_reverb_source(reverb_src);
    iplSourceRelease(&reverb_src);
    return true;
}

int s_context_client_key = 0;

void terminate_bridge_internal(bool from_context_cleanup) {
    FMODBridgeState& state = bridge_state();
    std::lock_guard<std::mutex> lock(state.mutex);

    ResonanceServer* server = ResonanceServer::get_singleton();
    if (!from_context_cleanup && server) {
        server->unregister_ipl_context_client(&s_context_client_key);
    }

    if (state.active.load(std::memory_order_acquire) && state.fn_terminate) {
        state.fn_terminate();
    }
    state.active.store(false, std::memory_order_release);
    state.bound_context = nullptr;

    if (server) {
        server->set_fmod_bridge_active(false);
    }
    // Intentionally do NOT call FreeLibrary/dlclose: phonon_fmod is owned by fmod-gdextension.
}

} // namespace

void ResonanceFMODBridge::_bind_methods() {
    ClassDB::bind_method(D_METHOD("init_fmod_bridge"), &ResonanceFMODBridge::init_fmod_bridge);
    ClassDB::bind_method(D_METHOD("terminate_fmod_bridge"), &ResonanceFMODBridge::terminate_fmod_bridge);
    ClassDB::bind_method(D_METHOD("is_fmod_bridge_active"), &ResonanceFMODBridge::is_fmod_bridge_active);
    ClassDB::bind_method(D_METHOD("sync_reverb_source"), &ResonanceFMODBridge::sync_reverb_source);

    ClassDB::bind_method(D_METHOD("init_bridge"), &ResonanceFMODBridge::init_bridge);
    ClassDB::bind_method(D_METHOD("shutdown_bridge"), &ResonanceFMODBridge::shutdown_bridge);
    ClassDB::bind_method(D_METHOD("rebind_after_reinit"), &ResonanceFMODBridge::rebind_after_reinit);
    ClassDB::bind_method(D_METHOD("is_bridge_loaded"), &ResonanceFMODBridge::is_bridge_loaded);
    ClassDB::bind_method(D_METHOD("is_bridge_initialized"), &ResonanceFMODBridge::is_bridge_initialized);
    ClassDB::bind_method(D_METHOD("add_fmod_source", "resonance_source_handle"), &ResonanceFMODBridge::add_fmod_source);
    ClassDB::bind_method(D_METHOD("remove_fmod_source", "fmod_handle"), &ResonanceFMODBridge::remove_fmod_source);
}

ResonanceFMODBridge::~ResonanceFMODBridge() {
    if (owns_session_) {
        terminate_fmod_bridge();
    }
}

void ResonanceFMODBridge::ipl_context_cleanup_callback(void* /*userdata*/) {
    terminate_bridge_internal(true);
}

bool ResonanceFMODBridge::init_fmod_bridge() {
    ResonanceServer* server = ResonanceServer::get_singleton();
    if (!server || !server->is_initialized()) {
        ERR_PRINT("ResonanceFMODBridge: ResonanceServer is not initialized.");
        return false;
    }

    FMODBridgeState& state = bridge_state();
    std::lock_guard<std::mutex> lock(state.mutex);

    IPLContext ctx = server->get_context_handle();
    IPLHRTF hrtf = server->get_hrtf_handle();
    const IPLSimulationSettings* sim_settings = server->get_simulation_settings_for_fmod();
    if (!ctx || !hrtf || !sim_settings) {
        ERR_PRINT("ResonanceFMODBridge: ResonanceServer context, HRTF, or simulation settings not ready.");
        return false;
    }

    if (state.active.load(std::memory_order_acquire) && state.bound_context == ctx) {
        owns_session_ = true;
        return true;
    }

    if (!load_phonon_fmod_symbols_locked(state)) {
        return false;
    }

    if (!validate_fmod_plugin_version(state)) {
        return false;
    }

    if (state.active.load(std::memory_order_acquire) && state.fn_terminate) {
        state.fn_terminate();
        state.active.store(false, std::memory_order_release);
        state.bound_context = nullptr;
    }

    state.fn_initialize(ctx);
    state.fn_set_hrtf(hrtf);
    state.fn_set_simulation_settings(*sim_settings);
    apply_reverb_source_locked(state, server);

    state.bound_context = ctx;
    state.active.store(true, std::memory_order_release);
    owns_session_ = true;

    server->register_ipl_context_client(&s_context_client_key, &ResonanceFMODBridge::ipl_context_cleanup_callback);
    server->set_fmod_bridge_active(true);

    UtilityFunctions::print_rich("[color=cyan]ResonanceFMODBridge:[/color] Initialized via loaded phonon_fmod module.");
    return true;
}

void ResonanceFMODBridge::terminate_fmod_bridge() {
    owns_session_ = false;
    terminate_bridge_internal(false);
}

bool ResonanceFMODBridge::is_fmod_bridge_active() const {
    return is_bridge_active_static();
}

bool ResonanceFMODBridge::sync_reverb_source() {
    FMODBridgeState& state = bridge_state();
    std::lock_guard<std::mutex> lock(state.mutex);
    if (!state.active.load(std::memory_order_acquire))
        return false;
    return apply_reverb_source_locked(state, ResonanceServer::get_singleton());
}

bool ResonanceFMODBridge::init_bridge() {
    return init_fmod_bridge();
}

void ResonanceFMODBridge::shutdown_bridge() {
    terminate_fmod_bridge();
}

bool ResonanceFMODBridge::rebind_after_reinit() {
    terminate_fmod_bridge();
    return init_fmod_bridge();
}

bool ResonanceFMODBridge::is_bridge_loaded() const {
    return is_bridge_loaded_static();
}

bool ResonanceFMODBridge::is_bridge_initialized() const {
    return is_fmod_bridge_active();
}

bool ResonanceFMODBridge::is_bridge_active_static() {
    return bridge_state().active.load(std::memory_order_acquire);
}

bool ResonanceFMODBridge::is_bridge_loaded_static() {
    return bridge_state().symbols_loaded.load(std::memory_order_acquire);
}

int32_t ResonanceFMODBridge::add_source(IPLSource source) {
    if (!source)
        return -1;
    FMODBridgeState& state = bridge_state();
    std::lock_guard<std::mutex> lock(state.mutex);
    if (!state.active.load(std::memory_order_acquire) || !state.fn_add_source)
        return -1;
    return static_cast<int32_t>(state.fn_add_source(source));
}

void ResonanceFMODBridge::remove_source(int32_t handle) {
    if (handle < 0)
        return;
    FMODBridgeState& state = bridge_state();
    std::lock_guard<std::mutex> lock(state.mutex);
    if (!state.active.load(std::memory_order_acquire) || !state.fn_remove_source)
        return;
    state.fn_remove_source(static_cast<IPLint32>(handle));
}

int32_t ResonanceFMODBridge::add_fmod_source(int32_t resonance_source_handle) {
    if (!is_bridge_active_static() || resonance_source_handle < 0)
        return -1;

    ResonanceServer* server = ResonanceServer::get_singleton();
    if (!server)
        return -1;

    IPLSource src = server->get_source_from_handle(resonance_source_handle);
    if (!src)
        return -1;

    const int32_t handle = add_source(src);
    iplSourceRelease(&src);
    return handle;
}

void ResonanceFMODBridge::remove_fmod_source(int32_t fmod_handle) {
    remove_source(fmod_handle);
}

} // namespace godot
