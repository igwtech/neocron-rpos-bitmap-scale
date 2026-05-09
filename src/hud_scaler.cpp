// neocron-rpos-bitmap-scale — Tier 2C v0.1: matrix-scale HUD bitmap upscaler.
//
// Scope after the PoC investigation (2026-05-09):
//   v1–v3 (matrix override of c8..c11): scales identity-matrix HUD draws
//          uniformly around screen centre. Works for RPOS windows. Edge
//          elements (top menu bar, bottom HP/STA/PSI bars, weapon selector)
//          get pushed off-screen because they live at NDC ±0.95 and even a
//          1.2× scale puts them at ±1.14 = off-screen.
//   v4 (RT redirect + composite): architecturally clean but a no-op visually
//          — NDC-based HUD geometry occupies the same screen-relative area
//          regardless of intermediate render-target size.
//
// Conclusion: matrix-scale is the only mechanism that produces visible
// scaling. Edge clipping is unavoidable without per-element pivot scaling
// (a much bigger investment). We default to 1.2× — gentle enough that the
// RPOS windows people open most (Inventory, Skills, Faction, etc.) become
// noticeably larger, while accepting that the always-on edge HUD stays at
// its 2004 pixel size (mitigated separately by Tier 2A font.ini scaling and
// Tier 2B rpos.ini window repositioning).

#include <windows.h>
#include <d3d9.h>
#include <reshade.hpp>
#include <atomic>
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <cmath>
#include <unordered_map>
#include <unordered_set>
#include <mutex>

namespace {

// ── tunables ────────────────────────────────────────────────────────
constexpr float HUD_SCALE = 1.2f;
const std::unordered_set<uint32_t> HUD_VS_CRCS = {
    0xcf3d7f97u,   // 2d.vs — RPOS frames, text quads, HP/STA/PSI bars
    0x92e9b61du,   // always-on overlay (cursor or damage flash)
};
// 2d.vs constant table: "local_to_screen_matrix" lives at c8..c11.
// Decoded from bytecode of 0xcf3d7f97 (cf3d7f97.dxbc, 348 bytes).
constexpr UINT HUD_MATRIX_REG = 8;

// ── CRC32 ────────────────────────────────────────────────────────────
uint32_t crc32(const uint8_t* data, size_t len) {
    uint32_t c = 0xFFFFFFFFu;
    for (size_t i = 0; i < len; ++i) {
        c ^= data[i];
        for (int k = 0; k < 8; ++k)
            c = (c >> 1) ^ (0xEDB88320u & -(int32_t)(c & 1));
    }
    return c ^ 0xFFFFFFFFu;
}

// ── pipeline → CRC ───────────────────────────────────────────────────
std::mutex g_pipeline_mu;
std::unordered_map<uint64_t, uint32_t> g_pipeline_to_crc;

// ── per-thread bound state ──────────────────────────────────────────
thread_local bool     t_z_enabled = true;
thread_local uint32_t t_vs_crc    = 0;

// ── stats ────────────────────────────────────────────────────────────
std::atomic<uint64_t> g_frame{0};
std::atomic<uint64_t> g_scaled_draws{0};
std::atomic<uint64_t> g_skipped_non_identity{0};

// ── ReShade callbacks ────────────────────────────────────────────────

void on_init_pipeline(reshade::api::device*,
                      reshade::api::pipeline_layout,
                      uint32_t subobject_count,
                      const reshade::api::pipeline_subobject* subobjects,
                      reshade::api::pipeline pipeline) {
    for (uint32_t i = 0; i < subobject_count; ++i) {
        const auto& s = subobjects[i];
        if (s.type == reshade::api::pipeline_subobject_type::vertex_shader) {
            auto* desc = static_cast<reshade::api::shader_desc*>(s.data);
            if (desc && desc->code && desc->code_size) {
                uint32_t c = crc32(static_cast<const uint8_t*>(desc->code), desc->code_size);
                std::lock_guard<std::mutex> g(g_pipeline_mu);
                g_pipeline_to_crc[pipeline.handle] = c;
            }
        }
    }
}

void on_bind_pipeline(reshade::api::command_list*,
                      reshade::api::pipeline_stage stages,
                      reshade::api::pipeline pipeline) {
    if (!((uint32_t)stages & (uint32_t)reshade::api::pipeline_stage::vertex_shader))
        return;
    std::lock_guard<std::mutex> g(g_pipeline_mu);
    auto it = g_pipeline_to_crc.find(pipeline.handle);
    t_vs_crc = (it != g_pipeline_to_crc.end()) ? it->second : 0;
}

void on_bind_pipeline_states(reshade::api::command_list*,
                             uint32_t count,
                             const reshade::api::dynamic_state* states,
                             const uint32_t* values) {
    for (uint32_t i = 0; i < count; ++i)
        if (states[i] == reshade::api::dynamic_state::depth_enable)
            t_z_enabled = (values[i] != 0);
}

inline bool is_hud_draw() {
    return !t_z_enabled && HUD_VS_CRCS.count(t_vs_crc) > 0;
}

bool is_identity_matrix(const float m[16]) {
    constexpr float EPS = 0.01f;
    for (int row = 0; row < 4; ++row)
        for (int col = 0; col < 4; ++col) {
            float expected = (row == col) ? 1.0f : 0.0f;
            if (fabsf(m[row * 4 + col] - expected) > EPS) return false;
        }
    return true;
}

void apply_hud_scale(reshade::api::command_list* cmd_list) {
    auto* dev = reinterpret_cast<IDirect3DDevice9*>(cmd_list->get_device()->get_native());
    if (!dev) return;

    float m[16];
    if (FAILED(dev->GetVertexShaderConstantF(HUD_MATRIX_REG, m, 4))) return;

    // Only override when the matrix is identity — that's when HUD vertices
    // arrive in NDC and our scale-from-origin is meaningful. Once we override
    // (the result isn't identity), the next read returns our scaled matrix
    // and we skip → no compounding.
    if (!is_identity_matrix(m)) {
        g_skipped_non_identity.fetch_add(1, std::memory_order_relaxed);
        return;
    }

    const float scaled_identity[16] = {
        HUD_SCALE, 0.0f,      0.0f, 0.0f,
        0.0f,      HUD_SCALE, 0.0f, 0.0f,
        0.0f,      0.0f,      1.0f, 0.0f,
        0.0f,      0.0f,      0.0f, 1.0f,
    };
    dev->SetVertexShaderConstantF(HUD_MATRIX_REG, scaled_identity, 4);
    g_scaled_draws.fetch_add(1, std::memory_order_relaxed);
}

bool on_draw(reshade::api::command_list* cmd, uint32_t, uint32_t, uint32_t, uint32_t) {
    if (is_hud_draw()) apply_hud_scale(cmd);
    return false;
}
bool on_draw_indexed(reshade::api::command_list* cmd, uint32_t, uint32_t, uint32_t, int32_t, uint32_t) {
    if (is_hud_draw()) apply_hud_scale(cmd);
    return false;
}

void on_present(reshade::api::effect_runtime*) {
    uint64_t f = g_frame.fetch_add(1, std::memory_order_relaxed) + 1;
    if ((f % 1800) == 0) {
        char buf[200];
        std::snprintf(buf, sizeof(buf),
            "rpos-bitmap-scale: frames=%llu scaled=%llu skipped=%llu (scale=%.2fx)",
            (unsigned long long)f,
            (unsigned long long)g_scaled_draws.load(std::memory_order_relaxed),
            (unsigned long long)g_skipped_non_identity.load(std::memory_order_relaxed),
            HUD_SCALE);
        reshade::log::message(reshade::log::level::info, buf);
    }
}

}  // namespace

extern "C" __declspec(dllexport) const char* NAME = "neocron-rpos-bitmap-scale";
extern "C" __declspec(dllexport) const char* DESCRIPTION =
    "Tier 2C HUD bitmap scaler — matrix-overrides 2d.vs identity transform to enlarge HUD windows";

BOOL WINAPI DllMain(HINSTANCE hmod, DWORD reason, LPVOID) {
    switch (reason) {
        case DLL_PROCESS_ATTACH:
            if (!reshade::register_addon(hmod)) return FALSE;
            reshade::register_event<reshade::addon_event::init_pipeline>(on_init_pipeline);
            reshade::register_event<reshade::addon_event::bind_pipeline>(on_bind_pipeline);
            reshade::register_event<reshade::addon_event::bind_pipeline_states>(on_bind_pipeline_states);
            reshade::register_event<reshade::addon_event::draw>(on_draw);
            reshade::register_event<reshade::addon_event::draw_indexed>(on_draw_indexed);
            reshade::register_event<reshade::addon_event::reshade_present>(on_present);
            reshade::log::message(reshade::log::level::info,
                "rpos-bitmap-scale: v0.1 (matrix scale, identity-only) registered");
            break;
        case DLL_PROCESS_DETACH:
            reshade::unregister_event<reshade::addon_event::reshade_present>(on_present);
            reshade::unregister_event<reshade::addon_event::draw_indexed>(on_draw_indexed);
            reshade::unregister_event<reshade::addon_event::draw>(on_draw);
            reshade::unregister_event<reshade::addon_event::bind_pipeline_states>(on_bind_pipeline_states);
            reshade::unregister_event<reshade::addon_event::bind_pipeline>(on_bind_pipeline);
            reshade::unregister_event<reshade::addon_event::init_pipeline>(on_init_pipeline);
            reshade::unregister_addon(hmod);
            break;
    }
    return TRUE;
}
