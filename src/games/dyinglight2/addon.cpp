/*
 * Copyright (C) 2025 Carlos Lopez
 * SPDX-License-Identifier: MIT
 */

#define ImTextureID ImU64
#define DEBUG_LEVEL_0

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <sstream>
#include <unordered_set>

#include <embed/shaders.h>

#include <deps/imgui/imgui.h>
#include <include/reshade.hpp>

#include "../../mods/shader.hpp"
#include "../../mods/swapchain_v2.hpp"
#include "../../utils/cross_addon.hpp"
#include "../../utils/settings.hpp"
#include "./shared.h"

namespace {

renodx::mods::shader::CustomShaders custom_shaders = {__ALL_CUSTOM_SHADERS};

ShaderInjectData shader_injection;

void ArmDl2Dx11ColorPathAudit();
void ArmDl2Dx11AdPathAudit();
void ArmDl2Dx11BffcPathAudit();

// Diagnostic switch: 1 keeps the FP16 resource upgrades, 0 disables them so
// the color chain runs on the game's original 8-bit targets. Read on device
// init, so it needs a game restart to take effect.
float dl2_enable_resource_upgrades = 1.f;

// Diagnostic switch: 0 loads no custom shaders at all. It is the only way to
// tell a shader-replacement artifact apart from a swapchain / resource
// upgrade artifact without rebuilding. Read at attach, needs a restart.
float dl2_enable_custom_shaders = 1.f;

// Diagnostic switch: logs the first large render targets a device creates, so
// the real scene-target format is readable from ReShade.log instead of being
// inferred from the swapchain format.
float dl2_log_render_targets = 0.f;

// Diagnostic switch: 0 keeps every replacement, 1..4 loads everything except
// one of the four core color-path shaders, so a broken step can be isolated
// without reverting files. Read at attach, needs a restart.
float dl2_disable_core_shader = 0.f;

std::atomic<uint32_t> dl2_render_target_probe_count = 0;
constexpr uint32_t DL2_RENDER_TARGET_PROBE_LIMIT = 48;

// Diagnostic switch: 0 disables the 0x78142288 / 0x80C96448 Screen->Additive
// blend patch in OnCreateDl2Pipeline / OnInitDl2Pipeline.
float dl2_enable_blend_patch = 1.f;

static float custom_ui_probe = 0.f;

renodx::utils::settings::Settings settings = {
    new renodx::utils::settings::Setting{
        .key = "ToneMapType",
        .binding = &shader_injection.tone_map_type,
        .value_type = renodx::utils::settings::SettingValueType::INTEGER,
        .default_value = 0.f,
        .can_reset = true,
        .label = "Tone Mapper",
        .section = "Tone Mapping",
        .tooltip = "Vanilla reproduces the game's own curve expression for expression, saturate included, so it is the reference to compare against. Vanilla+ keeps that curve up to its analytic inflection point (the positive root of its second derivative, solved from the curve constants in cb0, not a guessed pivot) and continues it with the tangent line, so highlights stop being compressed toward the curve's asymptote. The 3D LUT is still sampled in its own display-referred domain via max-channel normalisation and reconstructed afterwards, and the soft clip stays a grade on [0,1] values rather than becoming a second compression stage. Nothing compresses the released range yet, so set Peak Brightness to your display's measured peak or highlights will hard clip to white.",
        .labels = {"Vanilla", "Vanilla+"},
    },
    new renodx::utils::settings::Setting{
        .key = "CustomAutoExposurePower",
        .binding = &shader_injection.custom_auto_exposure_power,
        .default_value = 1.0f,
        .label = "Auto Exposure Power",
        .section = "Tone Mapping",
        .tooltip = "Power-mean exponent p for auto-exposure (1.0 = vanilla linear arithmetic mean; lower values reduce sun/specular hijacking without clipping).",
        .min = 0.1f,
        .max = 1.0f,
        .format = "%.2f",
        .is_enabled = []() { return shader_injection.tone_map_type >= 1; },
    },
    new renodx::utils::settings::Setting{
        .key = "CustomAeMeterMin",
        .binding = &shader_injection.custom_ae_meter_min,
        .default_value = 0.0f,
        .label = "AE Meter Min Luma",
        .section = "Tone Mapping",
        .tooltip = "Lower luminance clamp for samples entering 0x579DE1D7 auto-exposure metering (0.00 = vanilla off). With cb0[2].y ~ 0.18, 0.18 caps night exposure near 1.00.",
        .min = 0.0f,
        .max = 1.0f,
        .format = "%.2f",
        .is_enabled = []() { return shader_injection.tone_map_type >= 1; },
    },
    new renodx::utils::settings::Setting{
        .key = "CustomAeMeterMax",
        .binding = &shader_injection.custom_ae_meter_max,
        .default_value = 0.0f,
        .label = "AE Meter Max Luma",
        .section = "Tone Mapping",
        .tooltip = "Upper luminance clamp for samples entering 0x579DE1D7 auto-exposure metering (0.00 = vanilla unlimited). Try 0.80–2.00 to stop sun/sky spikes from causing sudden brightness jumps when blocked.",
        .min = 0.0f,
        .max = 5.0f,
        .format = "%.2f",
        .is_enabled = []() { return shader_injection.tone_map_type >= 1; },
    },
    new renodx::utils::settings::Setting{
        .key = "CustomAeMinMult",
        .binding = &shader_injection.custom_ae_min_mult,
        .default_value = 1.0f,
        .label = "Auto Exposure Min Mult",
        .section = "Tone Mapping",
        .tooltip = "Soft-floor multiplier on cb0[1].z (min_exposure) in 0xC0509F0A (1.0 = vanilla; higher values prevent sky-looking over-dimming without affecting indoors).",
        .min = 1.0f,
        .max = 8.0f,
        .format = "%.2f",
        .is_enabled = []() { return shader_injection.tone_map_type >= 1; },
    },
    new renodx::utils::settings::Setting{
        .key = "CustomAeMaxDiv",
        .binding = &shader_injection.custom_ae_max_div,
        .default_value = 1.0f,
        .label = "Auto Exposure Max Limit",
        .section = "Tone Mapping",
        .tooltip = "Soft-ceiling divisor on cb0[1].y (max_exposure) in 0xC0509F0A (1.00 = vanilla; higher values reduce over-brightening and washed-out haze in dim/overcast views).",
        .min = 1.0f,
        .max = 8.0f,
        .format = "%.2f",
        .is_enabled = []() { return shader_injection.tone_map_type >= 1; },
    },
    new renodx::utils::settings::Setting{
        .key = "CustomAeStrength",
        .binding = &shader_injection.custom_ae_strength,
        .default_value = 1.0f,
        .label = "Auto Exposure Strength",
        .section = "Tone Mapping",
        .tooltip = "EV-space damping on target_exposure around sqrt(min*max) in 0xC0509F0A (1.00 = vanilla; lower values reduce overcast/sky vs horizon brightness swings).",
        .min = 0.0f,
        .max = 1.0f,
        .format = "%.2f",
        .is_enabled = []() { return shader_injection.tone_map_type >= 1; },
    },
    new renodx::utils::settings::Setting{
        .key = "CustomShowAe",
        .binding = &shader_injection.custom_show_ae,
        .value_type = renodx::utils::settings::SettingValueType::BOOLEAN,
        .default_value = 0.f,
        .label = "Show Auto Exposure",
        .section = "Tone Mapping",
        .tooltip = "Overlays the live t1 auto-exposure scalar (e.g. E0.85, E12.34) in the top-left corner from 0x3E36DA5B.",
    },
    new renodx::utils::settings::Setting{
        .key = "CustomPeakRolloffType",
        .binding = &shader_injection.custom_peak_rolloff_type,
        .value_type = renodx::utils::settings::SettingValueType::INTEGER,
        .default_value = 0.f,
        .label = "Peak Roll-off Curve",
        .section = "Tone Mapping",
        .tooltip = "Hot-switchable BT.2020 per-channel peak roll-off in 0x268BAB6D: Exponential, Reinhard Piecewise, or Neutwo.",
        .labels = {"Exponential", "Reinhard Piecewise", "Neutwo"},
        .is_enabled = []() { return shader_injection.tone_map_type >= 1; },
    },
    new renodx::utils::settings::Setting{
        .key = "CustomPeakRolloffStart",
        .binding = &shader_injection.custom_peak_rolloff_start,
        .default_value = 0.f,
        .label = "Peak Roll-off Start",
        .section = "Tone Mapping",
        .tooltip = "Shoulder start between Game Brightness (0.00) and Peak Brightness (1.00) for Exponential / Reinhard Piecewise.",
        .min = 0.0f,
        .max = 1.0f,
        .format = "%.2f",
        .is_enabled = []() { return shader_injection.tone_map_type >= 1 && shader_injection.custom_peak_rolloff_type < 2.f; },
    },
    new renodx::utils::settings::Setting{
        .key = "ColorGradeHueCorrectionMethod",
        .binding = &shader_injection.custom_hue_correction_method,
        .value_type = renodx::utils::settings::SettingValueType::INTEGER,
        .default_value = 0.f,
        .label = "Hue Correction Method",
        .section = "Color Grading",
        .tooltip = "SDR tonemapper used as the hue reference in UserColorGrading (Reinhard, ACES Fitted AP1, or NeutralSDR per-channel).",
        .labels = {"Reinhard", "ACES Fitted", "NeutralSDR"},
        .is_enabled = []() { return shader_injection.tone_map_type >= 1; },
    },
    new renodx::utils::settings::Setting{
        .key = "ColorGradeHueCorrection",
        .binding = &shader_injection.custom_hue_correction,
        .default_value = 1.0f,
        .label = "Hue Correction",
        .section = "Color Grading",
        .tooltip = "Strength of SDR hue correction (0.00 = off, 1.00 = full SDR reference hue; preserves HDR luminance).",
        .min = 0.0f,
        .max = 1.0f,
        .format = "%.2f",
        .is_enabled = []() { return shader_injection.tone_map_type >= 1; },
    },
    new renodx::utils::settings::Setting{
        .key = "ColorGradeLUTStrength",
        .binding = &shader_injection.custom_lut_strength,
        .default_value = 1.0f,
        .label = "LUT Strength",
        .section = "Color Grading",
        .tooltip = "Game 3D LUT strength in 0x268BAB6D (1.00 = vanilla, lower values reduce color tint, haze, and lifted blacks).",
        .min = 0.0f,
        .max = 1.0f,
        .format = "%.2f",
        .is_enabled = []() { return shader_injection.tone_map_type >= 1; },
    },
    new renodx::utils::settings::Setting{
        .key = "CustomBloomStrength",
        .binding = &shader_injection.custom_bloom_strength,
        .default_value = 1.0f,
        .label = "Bloom Strength",
        .section = "Effects",
        .tooltip = "Scales bloom output in 0x78142288 (1.00 = vanilla; lower values reduce additive haze).",
        .min = 0.0f,
        .max = 1.0f,
        .format = "%.2f",
        .is_enabled = []() { return shader_injection.tone_map_type >= 1; },
    },
    new renodx::utils::settings::Setting{
        .key = "CustomLensDirt",
        .binding = &shader_injection.custom_lens_dirt,
        .default_value = 1.0f,
        .label = "Lens Dirt",
        .section = "Effects",
        .tooltip = "Scales lens dirt / rain smudge in 0x78142288 (0.00 = off, 1.00 = vanilla).",
        .min = 0.0f,
        .max = 1.0f,
        .format = "%.2f",
        .is_enabled = []() { return shader_injection.tone_map_type >= 1; },
    },
    new renodx::utils::settings::Setting{
        .key = "CustomVolumetricFog",
        .binding = &shader_injection.custom_volumetric_fog,
        .default_value = 1.0f,
        .label = "Volumetric Fog",
        .section = "Effects",
        .tooltip = "Scales 3D volumetric fog alpha in 0xEB0D2084 (1.00 = vanilla; lower values reduce hazy grey veil).",
        .min = 0.0f,
        .max = 1.0f,
        .format = "%.2f",
        .is_enabled = []() { return shader_injection.tone_map_type >= 1; },
    },
    new renodx::utils::settings::Setting{
        .key = "CustomUiProbe",
        .binding = &custom_ui_probe,
        .value_type = renodx::utils::settings::SettingValueType::BOOLEAN,
        .default_value = 0.f,
        .label = "Log Unhooked UI Shaders",
        .section = "Advanced",
        .tooltip = "Logs pixel shader hashes drawing to the UI composite or backbuffer-sized RGBA8/RGB10A2 targets that are not yet in custom_shaders.",
    },
    new renodx::utils::settings::Setting{
        .key = "ToneMapPeakNits",
        .binding = &shader_injection.peak_white_nits,
        .default_value = 1000.f,
        .can_reset = false,
        .label = "Peak Brightness",
        .section = "Tone Mapping",
        .tooltip = "Sets the value of peak white in nits",
        .min = 48.f,
        .max = 4000.f,
    },
    new renodx::utils::settings::Setting{
        .key = "ToneMapGameNits",
        .binding = &shader_injection.diffuse_white_nits,
        .default_value = 203.f,
        .label = "Game Brightness",
        .section = "Tone Mapping",
        .tooltip = "Paper white: the nits that the composite's 1.0 maps to on the HDR10 swapchain, and the anchor of the tone map shoulder. Vanilla looks brighter than this mod because vanilla writes SDR and Windows scales it by the 'SDR content brightness' slider, while this writes PQ directly. To match vanilla, set this near that slider's nits. Raising it also lowers the peak/game ratio, so highlights get flatter: 203 keeps ~4.9x headroom to a 1000 nit peak, 500 only keeps 2x.",
        .min = 48.f,
        .max = 500.f,
    },
    new renodx::utils::settings::Setting{
        .key = "ToneMapUINits",
        .binding = &shader_injection.graphics_white_nits,
        .default_value = 203.f,
        .label = "UI Brightness",
        .section = "Tone Mapping",
        .tooltip = "Nits that 100% UI white should reach. The ui_* shaders apply it as a plain linear gain of UI/Game, because the UI is blended into the same linear buffer the scene uses, so there is no separate decode to apply. Keep it equal to Game Brightness unless the HUD reads too dim next to the scene.",
        .min = 48.f,
        .max = 500.f,
    },
    new renodx::utils::settings::Setting{
        .key = "SwapChainDecoding",
        .binding = &shader_injection.swap_chain_decoding,
        .value_type = renodx::utils::settings::SettingValueType::INTEGER,
        .default_value = 0.f,
        .label = "Final Decode",
        .section = "Tone Mapping",
        .tooltip = "Transfer function of the composite handed to the swapchain proxy. Linear is correct and should stay: the swapchain upgrade rewrites the back buffer view from r8g8b8a8_unorm_srgb to r10g10b10a2_unorm, which is not an sRGB format, so nothing is encoded on write and the proxy receives linear light. Picking sRGB decodes it a second time and crushes mid grey from 0.18 to 0.023. Only change this if you replaced the whole color chain yourself.",
        .labels = {"Linear", "sRGB", "Gamma 2.2", "Gamma 2.4"},
    },
    new renodx::utils::settings::Setting{
        .key = "ColorGradeExposure",
        .binding = &shader_injection.tone_map_exposure,
        .default_value = 1.f,
        .label = "Exposure",
        .section = "Color Grading",
        .max = 2.f,
        .format = "%.2f",
        .is_enabled = []() { return shader_injection.tone_map_type >= 1; },
    },
    new renodx::utils::settings::Setting{
        .key = "ColorGradeHighlights",
        .binding = &shader_injection.tone_map_highlights,
        .default_value = 50.f,
        .label = "Highlights",
        .section = "Color Grading",
        .max = 100.f,
        .parse = [](float value) { return value * 0.02f; },
        .is_enabled = []() { return shader_injection.tone_map_type >= 1; },
    },
    new renodx::utils::settings::Setting{
        .key = "ColorGradeShadows",
        .binding = &shader_injection.tone_map_shadows,
        .default_value = 50.f,
        .label = "Shadows",
        .section = "Color Grading",
        .max = 100.f,
        .parse = [](float value) { return value * 0.02f; },
        .is_enabled = []() { return shader_injection.tone_map_type >= 1; },
    },
    new renodx::utils::settings::Setting{
        .key = "ColorGradeContrast",
        .binding = &shader_injection.tone_map_contrast,
        .default_value = 50.f,
        .label = "Contrast",
        .section = "Color Grading",
        .max = 100.f,
        .parse = [](float value) { return value * 0.02f; },
        .is_enabled = []() { return shader_injection.tone_map_type >= 1; },
    },
    new renodx::utils::settings::Setting{
        .key = "ColorGradeSaturation",
        .binding = &shader_injection.tone_map_saturation,
        .default_value = 50.f,
        .label = "Saturation",
        .section = "Color Grading",
        .max = 100.f,
        .parse = [](float value) { return value * 0.02f; },
        .is_enabled = []() { return shader_injection.tone_map_type >= 1; },
    },
    new renodx::utils::settings::Setting{
        .key = "ColorGradeHighlightSaturation",
        .binding = &shader_injection.tone_map_highlight_saturation,
        .default_value = 50.f,
        .label = "Highlight Saturation",
        .section = "Color Grading",
        .tooltip = "Adds or removes highlight color.",
        .max = 100.f,
        .is_enabled = []() { return shader_injection.tone_map_type >= 1; },
        .parse = [](float value) { return value * 0.02f; },
    },
    new renodx::utils::settings::Setting{
        .key = "ColorGradeBlowout",
        .binding = &shader_injection.tone_map_blowout,
        .default_value = 0.f,
        .label = "Blowout",
        .section = "Color Grading",
        .tooltip = "Controls highlight desaturation due to overexposure.",
        .max = 100.f,
        .parse = [](float value) { return value * 0.01f; },
        .is_enabled = []() { return shader_injection.tone_map_type >= 1; },
    },
    new renodx::utils::settings::Setting{
        .key = "ColorGradeFlare",
        .binding = &shader_injection.tone_map_flare,
        .default_value = 0.f,
        .label = "Flare",
        .section = "Color Grading",
        .tooltip = "Flare/Glare Compensation",
        .max = 100.f,
        .is_enabled = []() { return shader_injection.tone_map_type >= 1; },
        .parse = [](float value) { return value * 0.02f; },
    },
    new renodx::utils::settings::Setting{
        .key = "Dx11ResourceUpgrades",
        .binding = &dl2_enable_resource_upgrades,
        .value_type = renodx::utils::settings::SettingValueType::INTEGER,
        .default_value = 1.f,
        .label = "FP16 Resource Upgrades",
        .section = "Diagnostics",
        .tooltip = "Needs a restart. Isolates DX12 RGBA8 RT upgrade rules: Off (0 rules), All 3, 0x1ccc Typeless Only, UNORM Only, or sRGB Only.",
        .labels = {"Off", "All 3", "0x1ccc Typeless Only", "UNORM Only", "sRGB Only"},
    },
    new renodx::utils::settings::Setting{
        .key = "Dx11CustomShaders",
        .binding = &dl2_enable_custom_shaders,
        .value_type = renodx::utils::settings::SettingValueType::BOOLEAN,
        .default_value = 1.f,
        .label = "Custom Shaders",
        .section = "Diagnostics",
        .tooltip = "Needs a restart. Off loads zero shader replacements, so the image is the game's own output through the RenoDX swapchain. Use it to prove whether a visual artifact comes from a replaced shader or from the swapchain / resource upgrade path.",
        .labels = {"Off", "On"},
    },
    new renodx::utils::settings::Setting{
        .key = "Dx11BlendPatch",
        .binding = &dl2_enable_blend_patch,
        .value_type = renodx::utils::settings::SettingValueType::BOOLEAN,
        .default_value = 1.f,
        .label = "Bloom Blend Patch",
        .section = "Diagnostics",
        .tooltip = "Needs a restart. Off skips patching one_minus_dest_color -> one on 0x78142288 / 0x80C96448.",
        .labels = {"Off", "On"},
    },
    new renodx::utils::settings::Setting{
        .key = "Dx11LogRenderTargets",
        .binding = &dl2_log_render_targets,
        .value_type = renodx::utils::settings::SettingValueType::BOOLEAN,
        .default_value = 0.f,
        .label = "Log Render Targets",
        .section = "Diagnostics",
        .tooltip = "Logs the first 24 large DX11 render targets with their real format, so the scene-target format can be verified against the resource upgrade list.",
        .labels = {"Off", "On"},
    },
    new renodx::utils::settings::Setting{
        .key = "Dx11DisableCoreShader",
        .binding = &dl2_disable_core_shader,
        .value_type = renodx::utils::settings::SettingValueType::INTEGER,
        .default_value = 0.f,
        .label = "Disable Core Shader",
        .section = "Diagnostics",
        .tooltip = "Needs a restart. Loads every replacement except the selected one. Use it to find which step of the color chain breaks brightness instead of reverting files.",
        .labels = {"None", "0x3E36DA5B ToneMap", "0x268BAB6D LUT", "0xAD085E81 Gamma", "0xBFFC45AC Blit", "0xEB0D2084 Fog", "0xC0509F0A AE Adapt", "0x579DE1D7 AE Extract", "0x78142288 Bloom"},
    },
    new renodx::utils::settings::Setting{
        .value_type = renodx::utils::settings::SettingValueType::BUTTON,
        .label = "Capture DX11 Color Path",
        .section = "Diagnostics",
        .tooltip = "Arms a short DX11 resource-binding capture for the DL2 color path. It stops automatically after 256 target draws.",
        .on_change = []() { ArmDl2Dx11ColorPathAudit(); },
    },
    new renodx::utils::settings::Setting{
        .value_type = renodx::utils::settings::SettingValueType::BUTTON,
        .label = "Capture DX11 AD Path",
        .section = "Diagnostics",
        .tooltip = "Captures only the final 0xAD085E81 DX11 color-path draw. It stops automatically after 64 target draws.",
        .on_change = []() { ArmDl2Dx11AdPathAudit(); },
    },
    new renodx::utils::settings::Setting{
        .value_type = renodx::utils::settings::SettingValueType::BUTTON,
        .label = "Capture DX11 BFFC Path",
        .section = "Diagnostics",
        .tooltip = "Captures only the 0xBFFC45AC DX11 path for black-block investigation. It stops automatically after 64 target draws.",
        .on_change = []() { ArmDl2Dx11BffcPathAudit(); },
    },
};

void OnPresetOff() {
  renodx::utils::settings::UpdateSettings({
      {"ToneMapType", 0.f},
      {"CustomAutoExposurePower", 1.f},
      {"CustomAeMeterMin", 0.f},
      {"CustomAeMeterMax", 0.f},
      {"CustomAeMinMult", 1.f},
      {"CustomAeMaxDiv", 1.f},
      {"CustomAeStrength", 1.f},
      {"CustomShowAe", 0.f},
      {"CustomPeakRolloffType", 0.f},
      {"CustomPeakRolloffStart", 0.f},
      {"ColorGradeHueCorrectionMethod", 0.f},
      {"ColorGradeHueCorrection", 0.f},
      {"ColorGradeLUTStrength", 1.f},
      {"CustomBloomStrength", 1.f},
      {"CustomLensDirt", 1.f},
      {"CustomVolumetricFog", 1.f},
      {"CustomUiProbe", 0.f},
      {"ToneMapPeakNits", 203.f},
      {"ToneMapGameNits", 203.f},
      {"ToneMapUINits", 203.f},
      {"SwapChainDecoding", 0.f},
      {"ColorGradeExposure", 1.f},
      {"ColorGradeHighlights", 50.f},
      {"ColorGradeShadows", 50.f},
      {"ColorGradeContrast", 50.f},
      {"ColorGradeSaturation", 50.f},
      {"ColorGradeHighlightSaturation", 50.f},
      {"ColorGradeBlowout", 0.f},
      {"ColorGradeFlare", 0.f},
  });
}

void OnInitDevice(reshade::api::device* device) {
  // Each device gets its own probe budget. DL2 creates a dummy DX11 device
  // first, then the real DX12 one; without this reset the dummy would consume
  // the whole budget before DX12 resources are created.
  dl2_render_target_probe_count.store(0, std::memory_order_relaxed);

  if (device->get_api() == reshade::api::device_api::d3d11) {
    renodx::mods::shader::expected_constant_buffer_space = 0;
        renodx::mods::swapchain::v2::expected_constant_buffer_space = 0;
    return;
  }

  if (device->get_api() == reshade::api::device_api::d3d12) {
    renodx::mods::shader::expected_constant_buffer_space = 50;
    renodx::mods::swapchain::v2::expected_constant_buffer_space = 50;
  }
}

void ConfigureDl2Dx11ResourceUpgrades(reshade::api::device* device) {
  if (device == nullptr || device->get_api() != reshade::api::device_api::d3d11) return;

  // Fresh budget per device: DL2 creates and destroys a dummy-window device
  // before the real one, and that one must not eat the probe's log budget.
  dl2_render_target_probe_count.store(0, std::memory_order_relaxed);

  if (dl2_enable_resource_upgrades < 0.5f) {
    std::vector<renodx::utils::resource::ResourceUpgradeInfo> no_upgrades;
    renodx::utils::resource::upgrade::SetUpgradeInfos(device, no_upgrades);
    reshade::log::message(
        reshade::log::level::info,
        "[RenoDX] DL2 DX11 resource upgrades: disabled by setting.");
    return;
  }

  // The RGB10A2 rule is already size-independent and matches by format, not by
  // slot. Keep the UNORM rules strict: relaxing them matches every RGBA8 UNORM
  // render target at any size, including the deferred albedo/normal targets,
  // which then get an FP16 clone the lighting resolve never sees. That is the
  // "white untextured model" regression.
  auto dx11_resource_upgrade_infos = renodx::mods::swapchain::v2::resource_upgrade_infos;
  if (dx11_resource_upgrade_infos.empty()) return;
  renodx::utils::resource::upgrade::SetUpgradeInfos(device, dx11_resource_upgrade_infos);

  std::stringstream stream;
  stream << "[RenoDX] DL2 DX11 resource upgrades: "
         << dx11_resource_upgrade_infos.size() << " rules (typeless by slot, UNORM strict).";
  reshade::log::message(reshade::log::level::info, stream.str().c_str());
}

// resource handle -> per-(api,format) creation ordinal. Filled by the RT probe
// and read by the color-chain on_draw hook, so the shader's actual output can
// be matched to the exact index ResourceUpgradeInfo::index needs, in the SAME
// process the addon runs in (a devkit-mode trace is a different process and its
// indices are not transferable).
// cross_addon containers: these maps are written by addon event callbacks and
// read by shader on_draw hooks, which may run on a different module's
// allocation context. std::unordered_map/std::mutex across that boundary is UB
// in practice (allocator mismatch + re-entrant lock during device teardown).
struct Dl2RtProbeInfo {
  uint32_t all_size_ordinal = UINT32_MAX;
  uint32_t large_ordinal = UINT32_MAX;
  uint32_t swapchain_all_ordinal = UINT32_MAX;
};

static std::mutex dl2_probe_mutex;
static renodx::utils::cross_addon::unordered_map<uint64_t, Dl2RtProbeInfo> dl2_rt_ordinals;
static std::array<uint32_t, 2 * 256> dl2_all_format_ordinals = {};
static std::array<uint32_t, 2 * 256> dl2_large_format_ordinals = {};
static std::array<uint32_t, 2 * 256> dl2_swapchain_format_ordinals = {};

void OnDl2ProbeInitSwapchain(reshade::api::swapchain* swapchain, bool /*resize*/) {
  {
    const std::scoped_lock lock(dl2_probe_mutex);
    dl2_swapchain_format_ordinals.fill(0);
  }
  if (swapchain == nullptr) return;
  auto* device = swapchain->get_device();
  if (device == nullptr || device->get_api() == reshade::api::device_api::d3d11) return;

  const auto bb = swapchain->get_current_back_buffer();
  if (bb.handle == 0) return;
  const auto bb_desc = device->get_resource_desc(bb);
  if (bb_desc.texture.width < 16u || bb_desc.texture.height < 16u) return;

  static reshade::api::device* dl2_last_upgrade_device = nullptr;
  static uint32_t dl2_last_upgrade_w = 0;
  static uint32_t dl2_last_upgrade_h = 0;
  if (device == dl2_last_upgrade_device
      && bb_desc.texture.width == dl2_last_upgrade_w
      && bb_desc.texture.height == dl2_last_upgrade_h) return;
  dl2_last_upgrade_device = device;
  dl2_last_upgrade_w = bb_desc.texture.width;
  dl2_last_upgrade_h = bb_desc.texture.height;

  auto infos = renodx::mods::swapchain::v2::resource_upgrade_infos;
  // Lock all DX12 RGBA8 upgrade rules to exact active backbuffer dimensions so
  // non-backbuffer G-Buffer, shadow, AO, reflection, and DLSS-scaled targets are
  // never upgraded to FP16, while avoiding creation-order index drift on reload.
  const int upgrade_mode = static_cast<int>(dl2_enable_resource_upgrades + 0.5f);
  const int16_t bb_w = static_cast<int16_t>(bb_desc.texture.width);
  const int16_t bb_h = static_cast<int16_t>(bb_desc.texture.height);
  if (upgrade_mode == 1 || upgrade_mode == 2) {
    infos.push_back({
        .old_format = reshade::api::format::r8g8b8a8_typeless,
        .new_format = reshade::api::format::r16g16b16a16_float,
        .ignore_size = false,
        .use_resource_view_cloning = true,
        .use_resource_view_hot_swap = false,
        .aspect_ratio = renodx::mods::swapchain::v2::ResourceUpgradeInfo::ANY,
        .dimensions = {.width = bb_w, .height = bb_h, .depth = 1},
        .usage = static_cast<reshade::api::resource_usage>(0x1ccc),
    });
    // Upgrade only the exact 1/4-res popup/pause backdrop blur RTs
    // (usage=0x1cc4, no UAV) across Native/TAA/DLAA and every verified
    // DLSS/FSR/XeSS scale factor (1.0, 1/1.3, 2/3, 1/1.7, 0.58, 0.5, 1/2.3, 1/3).
    // Matching usage=0x1cc4 strictly avoids all 0x1ccc UAV targets and 1/16 RTs.
    std::vector<std::pair<int16_t, int16_t>> quarter_blur_sizes;
    for (const double scale : {1.0, 1.0 / 1.3, 2.0 / 3.0, 1.0 / 1.7, 0.58, 0.5, 1.0 / 2.3, 1.0 / 3.0}) {
      const auto render_w = std::max<uint32_t>(16u, static_cast<uint32_t>(std::lround(static_cast<double>(bb_w) * scale)));
      const auto render_h = std::max<uint32_t>(16u, static_cast<uint32_t>(std::lround(static_cast<double>(bb_h) * scale)));
      const auto qw = static_cast<int16_t>(std::max<uint32_t>(1u, (render_w + 3u) / 4u));
      const auto qh = static_cast<int16_t>(std::max<uint32_t>(1u, (render_h + 3u) / 4u));
      const std::pair<int16_t, int16_t> sz{qw, qh};
      if (std::find(quarter_blur_sizes.begin(), quarter_blur_sizes.end(), sz) == quarter_blur_sizes.end()) {
        quarter_blur_sizes.push_back(sz);
      }
    }
    for (const auto& [qw, qh] : quarter_blur_sizes) {
      infos.push_back({
          .old_format = reshade::api::format::r8g8b8a8_typeless,
          .new_format = reshade::api::format::r16g16b16a16_float,
          .ignore_size = false,
          .use_resource_view_cloning = true,
          .use_resource_view_hot_swap = false,
          .aspect_ratio = renodx::mods::swapchain::v2::ResourceUpgradeInfo::ANY,
          .dimensions = {.width = qw, .height = qh, .depth = 1},
          .usage = static_cast<reshade::api::resource_usage>(0x1cc4),
      });
    }
  }
  if (upgrade_mode == 1 || upgrade_mode == 3) {
    infos.push_back({
        .old_format = reshade::api::format::r8g8b8a8_unorm,
        .new_format = reshade::api::format::r16g16b16a16_float,
        .ignore_size = false,
        .use_resource_view_cloning = true,
        .aspect_ratio = renodx::mods::swapchain::v2::ResourceUpgradeInfo::ANY,
        .dimensions = {.width = bb_w, .height = bb_h, .depth = 1},
        .usage_include = reshade::api::resource_usage::render_target,
    });
  }
  if (upgrade_mode == 1 || upgrade_mode == 4) {
    infos.push_back({
        .old_format = reshade::api::format::r8g8b8a8_unorm_srgb,
        .new_format = reshade::api::format::r16g16b16a16_float,
        .ignore_size = false,
        .use_resource_view_cloning = true,
        .use_resource_view_hot_swap = true,
        .aspect_ratio = renodx::mods::swapchain::v2::ResourceUpgradeInfo::ANY,
        .dimensions = {.width = bb_w, .height = bb_h, .depth = 1},
        .usage_include = reshade::api::resource_usage::render_target,
    });
  }
  {
    std::stringstream s;
    s << "[RenoDX] DL2 DX12 upgrade rules: mode=" << upgrade_mode
      << " rules=" << infos.size() << " size=" << bb_w << "x" << bb_h;
    reshade::log::message(reshade::log::level::info, s.str().c_str());
  }
  renodx::utils::resource::upgrade::SetUpgradeInfos(device, infos);
}

// One-shot probe. The upgrade list is written against r8g8b8a8_* but nothing
// ever matched it (ReShade.log has zero "OnCreateResource(Upgrading" lines),
// so the scene target is created with some other format. Log the real ones
// instead of guessing.
void OnInitDl2RenderTargetProbe(
    reshade::api::device* device,
    const reshade::api::resource_desc& desc,
    const reshade::api::subresource_data* /*initial_data*/,
    reshade::api::resource_usage /*initial_state*/,
    reshade::api::resource resource) {
  if (dl2_log_render_targets < 0.5f) return;
  if (device == nullptr) return;
  // Probe both APIs. The scene chain formats may differ between DX11 and DX12,
  // and the upgrade rules have to be written against the DX12 ones too.
  if (desc.type != reshade::api::resource_type::texture_2d) return;
  if (!renodx::utils::bitwise::HasAnyFlag(desc.usage, reshade::api::resource_usage::render_target)) return;

  const uint32_t format_idx = static_cast<uint32_t>(desc.texture.format);
  if (format_idx >= 256u) return;
  const uint32_t format_key = (device->get_api() == reshade::api::device_api::d3d11 ? 0u : 1u) * 256u + format_idx;
  const bool is_large = desc.texture.width >= 1024 && desc.texture.height >= 512;

  Dl2RtProbeInfo probe_info;
  {
    const std::scoped_lock lock(dl2_probe_mutex);
    probe_info.all_size_ordinal = dl2_all_format_ordinals[format_key]++;
    probe_info.swapchain_all_ordinal = dl2_swapchain_format_ordinals[format_key]++;
    if (is_large) {
      probe_info.large_ordinal = dl2_large_format_ordinals[format_key]++;
    }
    dl2_rt_ordinals[resource.handle] = probe_info;
  }

  const bool is_rgba8_typeless = desc.texture.format == reshade::api::format::r8g8b8a8_typeless;
  if (!is_large && !is_rgba8_typeless) return;

  const auto index = dl2_render_target_probe_count.fetch_add(1);
  if (index >= DL2_RENDER_TARGET_PROBE_LIMIT && !is_rgba8_typeless) return;

  std::stringstream stream;
  stream << "[RenoDX] DL2 render target #" << index
         << " api=" << (device->get_api() == reshade::api::device_api::d3d11 ? "d3d11" : "d3d12")
         << ": format=" << desc.texture.format
         << ", all_idx=" << probe_info.all_size_ordinal
         << ", sc_idx=" << probe_info.swapchain_all_ordinal
         << ", large_idx=" << probe_info.large_ordinal
         << ", " << desc.texture.width << "x" << desc.texture.height
         << ", levels=" << desc.texture.levels
         << ", samples=" << desc.texture.samples
         << ", usage=0x" << std::hex << static_cast<uint32_t>(desc.usage) << std::dec
         << ", flags=0x" << std::hex << static_cast<uint32_t>(desc.flags) << std::dec
         << ", resource=0x" << std::hex << resource.handle << std::dec;
  reshade::log::message(reshade::log::level::info, stream.str().c_str());
}

struct Dl2Dx11AuditBinding {
  uint64_t view = 0;
  uint64_t resource = 0;
  uint32_t view_format = DXGI_FORMAT_UNKNOWN;
  uint32_t resource_format = DXGI_FORMAT_UNKNOWN;
  uint32_t width = 0;
  uint32_t height = 0;
  uint32_t depth_or_layers = 0;
  uint32_t bind_flags = 0;
  uint32_t misc_flags = 0;
  uint32_t first_level = 0;
  uint32_t level_count = 0;
  uint32_t first_slice = 0;
  uint32_t slice_count = 0;
  uint32_t samples = 1;
  bool tracked = false;
  bool is_clone = false;
  bool upgraded = false;
  uint64_t original_resource = 0;
  uint64_t clone_resource = 0;
  uint64_t clone_view = 0;
};

enum class Dl2Dx11AuditMode : uint32_t {
  NONE = 0,
  COLOR_PATH = 1,
  AD_PATH = 2,
  BFFC_PATH = 3,
};

static std::atomic<Dl2Dx11AuditMode> dl2_dx11_audit_mode = Dl2Dx11AuditMode::NONE;
static std::atomic<uint32_t> dl2_dx11_audit_count = 0;
static std::atomic<uint32_t> dl2_dx11_audit_generation = 0;
static std::atomic_bool dl2_dx11_constant_observers_registered = false;
static constexpr uint32_t DL2_DX11_COLOR_PATH_AUDIT_LIMIT = 256;
static constexpr uint32_t DL2_DX11_TARGETED_AUDIT_LIMIT = 64;
static constexpr std::size_t DL2_DX11_CONSTANT_SAMPLE_LIMIT = 128;

// D3D11 DEFAULT constant buffers are not directly readable, so arm-time CPU updates
// are cached only to correlate the AD draw's b0 binding with cb0[0].x.
struct Dl2Dx11ConstantSample {
  uint64_t resource = 0;
  uint32_t generation = 0;
  uint32_t size = 0;
  std::array<uint8_t, 16> bytes = {};
  bool valid = false;
};

struct Dl2Dx11MappedConstantBuffer {
  uint64_t resource = 0;
  uint32_t generation = 0;
  uint64_t offset = 0;
  uint64_t size = 0;
  uint8_t* data = nullptr;
  bool valid = false;
};

static std::array<Dl2Dx11ConstantSample, DL2_DX11_CONSTANT_SAMPLE_LIMIT> dl2_dx11_constant_samples = {};
static std::array<Dl2Dx11MappedConstantBuffer, DL2_DX11_CONSTANT_SAMPLE_LIMIT> dl2_dx11_mapped_constant_buffers = {};
static std::size_t dl2_dx11_next_constant_sample = 0;
static std::size_t dl2_dx11_next_mapped_constant_buffer = 0;
static std::mutex dl2_dx11_constant_observer_mutex;

void ClearDl2Dx11ConstantSamples() {
  const std::scoped_lock lock(dl2_dx11_constant_observer_mutex);
  for (auto& sample : dl2_dx11_constant_samples) sample = {};
  for (auto& mapping : dl2_dx11_mapped_constant_buffers) mapping = {};
  dl2_dx11_next_constant_sample = 0;
  dl2_dx11_next_mapped_constant_buffer = 0;
}

void CaptureDl2Dx11ConstantSample(
    reshade::api::resource resource,
    const void* buffer_data,
    uint64_t offset,
    uint64_t size) {
  if (resource.handle == 0u || buffer_data == nullptr || offset != 0u || size < sizeof(float) || size == UINT64_MAX) return;

  const auto generation = dl2_dx11_audit_generation.load(std::memory_order_acquire);
  const auto copy_size = static_cast<std::size_t>(std::min<uint64_t>(size, 16u));
  const auto* source = static_cast<const uint8_t*>(buffer_data);
  const std::scoped_lock lock(dl2_dx11_constant_observer_mutex);

  Dl2Dx11ConstantSample* sample = nullptr;
  for (auto& candidate : dl2_dx11_constant_samples) {
    if (candidate.valid && candidate.resource == resource.handle) {
      sample = &candidate;
      break;
    }
  }
  if (sample == nullptr) {
    sample = &dl2_dx11_constant_samples[dl2_dx11_next_constant_sample++ % DL2_DX11_CONSTANT_SAMPLE_LIMIT];
  }

  sample->resource = resource.handle;
  sample->generation = generation;
  sample->size = static_cast<uint32_t>(size);
  sample->bytes.fill(0u);
  std::memcpy(sample->bytes.data(), source, copy_size);
  sample->valid = true;
}

bool OnDl2Dx11UpdateBufferRegion(
    reshade::api::device* device,
    const void* buffer_data,
    reshade::api::resource resource,
    uint64_t offset,
    uint64_t size) {
  if (device == nullptr || device->get_api() != reshade::api::device_api::d3d11) return false;
  const auto mode = dl2_dx11_audit_mode.load(std::memory_order_acquire);
  if (mode != Dl2Dx11AuditMode::COLOR_PATH && mode != Dl2Dx11AuditMode::AD_PATH) return false;
  CaptureDl2Dx11ConstantSample(resource, buffer_data, offset, size);
  return false;
}

void OnDl2Dx11MapBufferRegion(
    reshade::api::device* device,
    reshade::api::resource resource,
    uint64_t offset,
    uint64_t size,
    reshade::api::map_access /*access*/,
    void** mapped_data) {
  if (device == nullptr || device->get_api() != reshade::api::device_api::d3d11) return;
  const auto mode = dl2_dx11_audit_mode.load(std::memory_order_acquire);
  if ((mode != Dl2Dx11AuditMode::COLOR_PATH && mode != Dl2Dx11AuditMode::AD_PATH)
      || resource.handle == 0u || mapped_data == nullptr || *mapped_data == nullptr) {
    return;
  }

  const std::scoped_lock lock(dl2_dx11_constant_observer_mutex);
  Dl2Dx11MappedConstantBuffer* mapping = nullptr;
  for (auto& candidate : dl2_dx11_mapped_constant_buffers) {
    if (candidate.valid && candidate.resource == resource.handle) {
      mapping = &candidate;
      break;
    }
  }
  if (mapping == nullptr) {
    mapping = &dl2_dx11_mapped_constant_buffers[dl2_dx11_next_mapped_constant_buffer++ % DL2_DX11_CONSTANT_SAMPLE_LIMIT];
  }
  *mapping = {
      .resource = resource.handle,
      .generation = dl2_dx11_audit_generation.load(std::memory_order_relaxed),
      .offset = offset,
      .size = size,
      .data = static_cast<uint8_t*>(*mapped_data),
      .valid = true,
  };
}

void OnDl2Dx11UnmapBufferRegion(reshade::api::device* device, reshade::api::resource resource) {
  if (device == nullptr || device->get_api() != reshade::api::device_api::d3d11) return;
  const auto mode = dl2_dx11_audit_mode.load(std::memory_order_acquire);
  if ((mode != Dl2Dx11AuditMode::COLOR_PATH && mode != Dl2Dx11AuditMode::AD_PATH) || resource.handle == 0u) return;

  const auto generation = dl2_dx11_audit_generation.load(std::memory_order_acquire);
  const std::scoped_lock lock(dl2_dx11_constant_observer_mutex);
  for (auto& mapping : dl2_dx11_mapped_constant_buffers) {
    if (!mapping.valid || mapping.resource != resource.handle) continue;
    if (mapping.generation == generation && mapping.offset == 0u && mapping.data != nullptr) {
      uint64_t mapped_size = mapping.size;
      if (mapped_size == UINT64_MAX) {
        const auto desc = device->get_resource_desc(resource);
        mapped_size = desc.type == reshade::api::resource_type::buffer ? desc.buffer.size : 0u;
      }
      const auto copy_size = static_cast<std::size_t>(std::min<uint64_t>(mapped_size, 16u));
      if (copy_size >= sizeof(float)) {
        Dl2Dx11ConstantSample* sample = nullptr;
        for (auto& candidate : dl2_dx11_constant_samples) {
          if (candidate.valid && candidate.resource == mapping.resource) {
            sample = &candidate;
            break;
          }
        }
        if (sample == nullptr) {
          sample = &dl2_dx11_constant_samples[dl2_dx11_next_constant_sample++ % DL2_DX11_CONSTANT_SAMPLE_LIMIT];
        }
        sample->resource = mapping.resource;
        sample->generation = generation;
        sample->size = static_cast<uint32_t>(mapped_size);
        sample->bytes.fill(0u);
        std::memcpy(sample->bytes.data(), mapping.data, copy_size);
        sample->valid = true;
      }
    }
    mapping = {};
    return;
  }
}

void RegisterDl2Dx11ConstantObservers() {
  if (dl2_dx11_constant_observers_registered.exchange(true, std::memory_order_acq_rel)) return;
  reshade::register_event<reshade::addon_event::update_buffer_region>(OnDl2Dx11UpdateBufferRegion);
  reshade::register_event<reshade::addon_event::map_buffer_region>(OnDl2Dx11MapBufferRegion);
  reshade::register_event<reshade::addon_event::unmap_buffer_region>(OnDl2Dx11UnmapBufferRegion);
}

void UnregisterDl2Dx11ConstantObservers() {
  if (!dl2_dx11_constant_observers_registered.exchange(false, std::memory_order_acq_rel)) return;
  reshade::unregister_event<reshade::addon_event::update_buffer_region>(OnDl2Dx11UpdateBufferRegion);
  reshade::unregister_event<reshade::addon_event::map_buffer_region>(OnDl2Dx11MapBufferRegion);
  reshade::unregister_event<reshade::addon_event::unmap_buffer_region>(OnDl2Dx11UnmapBufferRegion);
}

void DisarmDl2Dx11Audit() {
  dl2_dx11_audit_mode.store(Dl2Dx11AuditMode::NONE, std::memory_order_release);
  UnregisterDl2Dx11ConstantObservers();
  ClearDl2Dx11ConstantSamples();
}

const char* Dl2Dx11AuditModeName(Dl2Dx11AuditMode mode) {
  switch (mode) {
    case Dl2Dx11AuditMode::COLOR_PATH:
      return "color-path";
    case Dl2Dx11AuditMode::AD_PATH:
      return "ad-path";
    case Dl2Dx11AuditMode::BFFC_PATH:
      return "bffc-path";
    default:
      return "none";
  }
}

bool IsDl2Dx11AuditTarget(Dl2Dx11AuditMode mode, uint32_t shader_hash) {
  switch (mode) {
    case Dl2Dx11AuditMode::COLOR_PATH:
      return shader_hash == 0x3E36DA5B || shader_hash == 0x268BAB6D || shader_hash == 0xAD085E81;
    case Dl2Dx11AuditMode::AD_PATH:
      return shader_hash == 0xAD085E81;
    case Dl2Dx11AuditMode::BFFC_PATH:
      return shader_hash == 0xBFFC45AC;
    default:
      return false;
  }
}

uint32_t Dl2Dx11AuditLimit(Dl2Dx11AuditMode mode) {
  return mode == Dl2Dx11AuditMode::COLOR_PATH ? DL2_DX11_COLOR_PATH_AUDIT_LIMIT : DL2_DX11_TARGETED_AUDIT_LIMIT;
}

void PopulateDl2Dx11TrackedViewData(Dl2Dx11AuditBinding* binding) {
  if (binding == nullptr || binding->view == 0u) return;

  const reshade::api::resource_view view = {binding->view};
  renodx::utils::resource::GetResourceViewInfo(view, [binding](const renodx::utils::resource::ResourceViewInfo& info) {
    binding->tracked = !info.destroyed;
    binding->is_clone = info.is_clone;
    binding->upgraded = info.upgraded;
    binding->original_resource = info.original_resource.handle;
    binding->clone_resource = info.clone_resource.handle;
    binding->clone_view = info.clone.handle;
  });
}

void PopulateDl2Dx11TextureData(Dl2Dx11AuditBinding* binding, ID3D11View* native_view) {
  if (binding == nullptr || native_view == nullptr) return;

  ID3D11Resource* native_resource = nullptr;
  native_view->GetResource(&native_resource);
  if (native_resource == nullptr) return;
  binding->resource = reinterpret_cast<uint64_t>(native_resource);

  D3D11_RESOURCE_DIMENSION dimension = D3D11_RESOURCE_DIMENSION_UNKNOWN;
  native_resource->GetType(&dimension);
  if (dimension == D3D11_RESOURCE_DIMENSION_TEXTURE2D) {
    ID3D11Texture2D* texture = nullptr;
    if (SUCCEEDED(native_resource->QueryInterface(IID_PPV_ARGS(&texture)))) {
      D3D11_TEXTURE2D_DESC desc = {};
      texture->GetDesc(&desc);
      binding->resource_format = desc.Format;
      binding->width = desc.Width;
      binding->height = desc.Height;
      binding->depth_or_layers = desc.ArraySize;
      binding->bind_flags = desc.BindFlags;
      binding->misc_flags = desc.MiscFlags;
      binding->level_count = desc.MipLevels;
      binding->samples = desc.SampleDesc.Count;
      texture->Release();
    }
  } else if (dimension == D3D11_RESOURCE_DIMENSION_TEXTURE3D) {
    ID3D11Texture3D* texture = nullptr;
    if (SUCCEEDED(native_resource->QueryInterface(IID_PPV_ARGS(&texture)))) {
      D3D11_TEXTURE3D_DESC desc = {};
      texture->GetDesc(&desc);
      binding->resource_format = desc.Format;
      binding->width = desc.Width;
      binding->height = desc.Height;
      binding->depth_or_layers = desc.Depth;
      binding->bind_flags = desc.BindFlags;
      binding->misc_flags = desc.MiscFlags;
      binding->level_count = desc.MipLevels;
      texture->Release();
    }
  }

  native_resource->Release();
}

Dl2Dx11AuditBinding DescribeDl2Dx11Srv(ID3D11ShaderResourceView* srv) {
  Dl2Dx11AuditBinding binding = {};
  if (srv == nullptr) return binding;
  binding.view = reinterpret_cast<uint64_t>(srv);

  D3D11_SHADER_RESOURCE_VIEW_DESC desc = {};
  srv->GetDesc(&desc);
  binding.view_format = desc.Format;
  switch (desc.ViewDimension) {
    case D3D11_SRV_DIMENSION_TEXTURE2D:
      binding.first_level = desc.Texture2D.MostDetailedMip;
      binding.level_count = desc.Texture2D.MipLevels;
      break;
    case D3D11_SRV_DIMENSION_TEXTURE2DARRAY:
      binding.first_level = desc.Texture2DArray.MostDetailedMip;
      binding.level_count = desc.Texture2DArray.MipLevels;
      binding.first_slice = desc.Texture2DArray.FirstArraySlice;
      binding.slice_count = desc.Texture2DArray.ArraySize;
      break;
    case D3D11_SRV_DIMENSION_TEXTURE3D:
      binding.first_level = desc.Texture3D.MostDetailedMip;
      binding.level_count = desc.Texture3D.MipLevels;
      break;
    default:
      break;
  }
  PopulateDl2Dx11TextureData(&binding, srv);
  PopulateDl2Dx11TrackedViewData(&binding);
  return binding;
}

Dl2Dx11AuditBinding DescribeDl2Dx11Rtv(ID3D11RenderTargetView* rtv) {
  Dl2Dx11AuditBinding binding = {};
  if (rtv == nullptr) return binding;
  binding.view = reinterpret_cast<uint64_t>(rtv);

  D3D11_RENDER_TARGET_VIEW_DESC desc = {};
  rtv->GetDesc(&desc);
  binding.view_format = desc.Format;
  switch (desc.ViewDimension) {
    case D3D11_RTV_DIMENSION_TEXTURE2D:
      binding.first_level = desc.Texture2D.MipSlice;
      binding.level_count = 1;
      break;
    case D3D11_RTV_DIMENSION_TEXTURE2DARRAY:
      binding.first_level = desc.Texture2DArray.MipSlice;
      binding.level_count = 1;
      binding.first_slice = desc.Texture2DArray.FirstArraySlice;
      binding.slice_count = desc.Texture2DArray.ArraySize;
      break;
    case D3D11_RTV_DIMENSION_TEXTURE3D:
      binding.first_level = desc.Texture3D.MipSlice;
      binding.level_count = 1;
      binding.first_slice = desc.Texture3D.FirstWSlice;
      binding.slice_count = desc.Texture3D.WSize;
      break;
    default:
      break;
  }
  PopulateDl2Dx11TextureData(&binding, rtv);
  PopulateDl2Dx11TrackedViewData(&binding);
  return binding;
}

void LogDl2Dx11AuditBinding(std::stringstream* stream, const char* label, const Dl2Dx11AuditBinding& binding) {
  if (stream == nullptr || label == nullptr) return;
  *stream << " " << label << "(view=" << PRINT_PTR(binding.view)
          << ",res=" << PRINT_PTR(binding.resource)
          << ",view_fmt=0x" << std::hex << binding.view_format
          << ",res_fmt=0x" << binding.resource_format << std::dec
          << ",size=" << binding.width << "x" << binding.height
          << ",depth_layers=" << binding.depth_or_layers
          << ",mips=" << binding.first_level << "/" << binding.level_count
          << ",slice=" << binding.first_slice << "/" << binding.slice_count
          << ",samples=" << binding.samples
          << ",bind=0x" << std::hex << binding.bind_flags
          << ",misc=0x" << binding.misc_flags << std::dec
          << ",tracked=" << (binding.tracked ? 1 : 0)
          << ",clone=" << (binding.is_clone ? 1 : 0)
          << ",upgraded=" << (binding.upgraded ? 1 : 0)
          << ",orig_res=" << PRINT_PTR(binding.original_resource)
          << ",clone_res=" << PRINT_PTR(binding.clone_resource)
          << ",clone_view=" << PRINT_PTR(binding.clone_view) << ")";
}

void AuditDl2Dx11ColorPath(uint32_t shader_hash, reshade::api::command_list* cmd_list) {
  if (cmd_list == nullptr || cmd_list->get_device() == nullptr
      || cmd_list->get_device()->get_api() != reshade::api::device_api::d3d11) {
    return;
  }

  const auto mode = dl2_dx11_audit_mode.load(std::memory_order_acquire);
  if (!IsDl2Dx11AuditTarget(mode, shader_hash)) return;

  const uint32_t sequence = dl2_dx11_audit_count.fetch_add(1, std::memory_order_relaxed);
  const uint32_t limit = Dl2Dx11AuditLimit(mode);
  if (sequence >= limit) {
    DisarmDl2Dx11Audit();
    return;
  }

  auto* context = reinterpret_cast<ID3D11DeviceContext*>(cmd_list->get_native());
  if (context == nullptr) return;

  ID3D11ShaderResourceView* srvs[2] = {};
  ID3D11RenderTargetView* rtv = nullptr;
  ID3D11Buffer* cb0 = nullptr;
  context->PSGetShaderResources(0, 2, srvs);
  context->OMGetRenderTargets(1, &rtv, nullptr);
  if (shader_hash == 0xAD085E81) context->PSGetConstantBuffers(0, 1, &cb0);

  const auto t0 = DescribeDl2Dx11Srv(srvs[0]);
  const auto t1 = DescribeDl2Dx11Srv(srvs[1]);
  const auto output = DescribeDl2Dx11Rtv(rtv);

  UINT viewport_count = 0;
  context->RSGetViewports(&viewport_count, nullptr);
  const UINT viewport_capacity = std::min<UINT>(
      viewport_count,
      D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE);
  std::array<D3D11_VIEWPORT, D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE> viewports = {};
  if (viewport_capacity > 0u) {
    UINT requested_viewports = viewport_capacity;
    context->RSGetViewports(&requested_viewports, viewports.data());
    viewport_count = requested_viewports;
  }

  UINT scissor_count = 0;
  context->RSGetScissorRects(&scissor_count, nullptr);
  const UINT scissor_capacity = std::min<UINT>(
      scissor_count,
      D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE);
  std::array<D3D11_RECT, D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE> scissors = {};
  if (scissor_capacity > 0u) {
    UINT requested_scissors = scissor_capacity;
    context->RSGetScissorRects(&requested_scissors, scissors.data());
    scissor_count = requested_scissors;
  }

  D3D11_BUFFER_DESC cb0_desc = {};
  bool cb0_x_valid = false;
  float cb0_x = 0.f;
  uint32_t cb0_sample_size = 0u;
  uint32_t cb0_sample_generation = 0u;
  if (cb0 != nullptr) {
    cb0->GetDesc(&cb0_desc);
    const auto cb0_handle = reinterpret_cast<uint64_t>(cb0);
    const auto generation = dl2_dx11_audit_generation.load(std::memory_order_acquire);
    const std::scoped_lock lock(dl2_dx11_constant_observer_mutex);
    for (const auto& sample : dl2_dx11_constant_samples) {
      if (!sample.valid || sample.resource != cb0_handle || sample.generation != generation) continue;
      std::memcpy(&cb0_x, sample.bytes.data(), sizeof(cb0_x));
      cb0_sample_size = sample.size;
      cb0_sample_generation = sample.generation;
      cb0_x_valid = true;
      break;
    }
  }

  uint64_t last_pipeline = 0u;
  uint64_t pixel_pipeline = 0u;
  uint64_t replacement_pipeline = 0u;
  uint32_t replacement_stages = 0u;
  bool pipeline_is_replacement = false;
  bool pipeline_details_found = false;
  if (auto* shader_state = renodx::utils::shader::GetCurrentState(cmd_list); shader_state != nullptr) {
    last_pipeline = shader_state->last_pipeline.handle;
    if (auto* pixel_state = renodx::utils::shader::GetCurrentPixelState(shader_state); pixel_state != nullptr) {
      pixel_pipeline = pixel_state->pipeline.handle;
    }
    const auto pipeline_for_details = pixel_pipeline != 0u ? pixel_pipeline : last_pipeline;
    if (pipeline_for_details != 0u) {
      pipeline_details_found = renodx::utils::shader::GetPipelineShaderDetails(
          reshade::api::pipeline{pipeline_for_details},
          [&](const auto& details) {
            replacement_pipeline = details.replacement_pipeline.handle;
            replacement_stages = static_cast<uint32_t>(details.replacement_stages);
            pipeline_is_replacement = details.is_replacement;
          });
    }
  }

  std::stringstream stream;
  stream << "[RenoDX] DL2 DX11 " << Dl2Dx11AuditModeName(mode) << " audit #" << (sequence + 1)
         << " shader=" << PRINT_CRC32(shader_hash)
         << " cmd=" << PRINT_PTR(cmd_list->get_native())
         << " generation=" << dl2_dx11_audit_generation.load(std::memory_order_relaxed);
  LogDl2Dx11AuditBinding(&stream, "t0", t0);
  LogDl2Dx11AuditBinding(&stream, "t1", t1);
  LogDl2Dx11AuditBinding(&stream, "rtv0", output);
  stream << " cb0=" << PRINT_PTR(reinterpret_cast<uint64_t>(cb0))
         << " cb0_bytes=" << cb0_desc.ByteWidth
         << " cb0_usage=" << static_cast<uint32_t>(cb0_desc.Usage)
         << " cb0_cpu=0x" << std::hex << cb0_desc.CPUAccessFlags << std::dec
         << " cb0_x_valid=" << (cb0_x_valid ? 1 : 0);
  if (cb0_x_valid) {
    stream << " cb0_x=" << cb0_x
           << " cb0_sample_size=" << cb0_sample_size
           << " cb0_sample_generation=" << cb0_sample_generation;
  }
  stream << " viewport_count=" << viewport_count;
  for (UINT i = 0; i < viewport_count && i < viewport_capacity; ++i) {
    const auto& viewport = viewports[i];
    stream << " vp" << i << "=(" << viewport.TopLeftX << "," << viewport.TopLeftY
           << "," << viewport.Width << "x" << viewport.Height
           << ",z=" << viewport.MinDepth << ".." << viewport.MaxDepth << ")";
  }
  stream << " scissor_count=" << scissor_count;
  for (UINT i = 0; i < scissor_count && i < scissor_capacity; ++i) {
    const auto& scissor = scissors[i];
    stream << " sc" << i << "=(" << scissor.left << "," << scissor.top
           << ".." << scissor.right << "," << scissor.bottom << ")";
  }
  stream << " last_pipeline=" << PRINT_PTR(last_pipeline)
         << " pixel_pipeline=" << PRINT_PTR(pixel_pipeline)
         << " pipeline_details=" << (pipeline_details_found ? 1 : 0)
         << " pipeline_is_replacement=" << (pipeline_is_replacement ? 1 : 0)
         << " replacement_pipeline=" << PRINT_PTR(replacement_pipeline)
         << " replacement_stages=0x" << std::hex << replacement_stages << std::dec
         << " replacement_bound=" << ((pipeline_is_replacement
                                             || (pixel_pipeline != 0u && pixel_pipeline == replacement_pipeline))
                                            ? 1
                                            : 0);
  reshade::log::message(reshade::log::level::info, stream.str().c_str());

  if (sequence + 1u >= limit) {
    DisarmDl2Dx11Audit();
    std::stringstream disarm_message;
    disarm_message << "[RenoDX] DL2 DX11 " << Dl2Dx11AuditModeName(mode)
                   << " audit disarmed after reaching its " << limit << "-draw budget.";
    reshade::log::message(
        reshade::log::level::info,
        disarm_message.str().c_str());
  }

  if (srvs[0] != nullptr) srvs[0]->Release();
  if (srvs[1] != nullptr) srvs[1]->Release();
  if (rtv != nullptr) rtv->Release();
  if (cb0 != nullptr) cb0->Release();
}

// The final 0xAD085E81 draw is pow(color, cb0[0].x). Everything the swapchain
// proxy sees has been through that exponent, so if the game's own gamma control
// moves it away from 1.0 the container holds pow(linear, e) and no fixed decode
// setting can be right. D3D11 DEFAULT constant buffers are not readable from the
// addon, so the value is taken from the CPU-side upload the game already does.
// Observers stay registered only until one value has been logged.
// Returns true while the lookup should still be retried on a later frame.
bool TryAppendDl2Dx11AdConstant(ID3D11DeviceContext* context, std::stringstream* stream) {
  if (context == nullptr || stream == nullptr) return false;

  constexpr uint32_t AD_CONSTANT_ATTEMPT_LIMIT = 30;
  static std::atomic_bool ad_constant_logged = false;
  static std::atomic<uint32_t> ad_constant_attempts = 0;
  if (ad_constant_logged.load(std::memory_order_acquire)) return false;
  if (ad_constant_attempts.fetch_add(1, std::memory_order_acq_rel) >= AD_CONSTANT_ATTEMPT_LIMIT) {
    UnregisterDl2Dx11ConstantObservers();
    return false;
  }

  RegisterDl2Dx11ConstantObservers();

  ID3D11Buffer* cb0 = nullptr;
  context->PSGetConstantBuffers(0, 1, &cb0);
  if (cb0 == nullptr) return true;

  D3D11_BUFFER_DESC cb0_desc = {};
  cb0->GetDesc(&cb0_desc);
  const auto cb0_handle = reinterpret_cast<uint64_t>(cb0);
  cb0->Release();

  float cb0_x = 0.f;
  bool found = false;
  {
    const auto generation = dl2_dx11_audit_generation.load(std::memory_order_acquire);
    const std::scoped_lock lock(dl2_dx11_constant_observer_mutex);
    for (const auto& sample : dl2_dx11_constant_samples) {
      if (!sample.valid || sample.resource != cb0_handle || sample.generation != generation) continue;
      std::memcpy(&cb0_x, sample.bytes.data(), sizeof(cb0_x));
      found = true;
      break;
    }
  }
  if (!found) return true;  // Retried on the next frame; the upload may not be cached yet.

  *stream << " cb0_bytes=" << cb0_desc.ByteWidth
          << " cb0_x=" << cb0_x
          << " ad_is_passthrough=" << ((cb0_x > 0.9999f && cb0_x < 1.0001f) ? 1 : 0);
  ad_constant_logged.store(true, std::memory_order_release);
  UnregisterDl2Dx11ConstantObservers();
  return false;
}

// Current RTV per command list, used by the color-chain ordinal probe below.
static std::atomic<uint64_t> dl2_ui_composite_resource{0};
static renodx::utils::cross_addon::unordered_map<uint64_t, uint64_t> dl2_current_rtv;  // cmd_list -> rtv0

void OnDl2BindRenderTargets(
    reshade::api::command_list* cmd_list,
    uint32_t count,
    const reshade::api::resource_view* rtvs,
    reshade::api::resource_view /*dsv*/) {
  if (cmd_list == nullptr) return;
  if (custom_ui_probe < 0.5f && dl2_log_render_targets < 0.5f) return;
  const std::scoped_lock lock(dl2_probe_mutex);
  if (count == 0 || rtvs == nullptr) {
    dl2_current_rtv.erase(reinterpret_cast<uint64_t>(cmd_list));
    return;
  }
  dl2_current_rtv[reinterpret_cast<uint64_t>(cmd_list)] = rtvs[0].handle;
}

// One-shot "is this hash actually present in the running build" probe.
// Logs the first draw that uses each registered hash together with the active
// API, so a DX11-only hash list can be separated from a DX12 one without a dump.
void InstallReplacementHitLogging() {
  for (auto& [shader_hash, shader] : custom_shaders) {
    const auto prior_on_draw = shader.on_draw;
    shader.on_draw = [shader_hash, prior_on_draw](reshade::api::command_list* cmd_list) {
      if (prior_on_draw != nullptr && !prior_on_draw(cmd_list)) return false;

      static std::mutex hit_mutex;
      static std::unordered_set<uint32_t> logged_hashes;
      bool first_hit = false;
      {
        const std::scoped_lock lock(hit_mutex);
        first_hit = logged_hashes.insert(shader_hash).second;
      }
      if (cmd_list == nullptr || cmd_list->get_device() == nullptr) return true;
      const auto api = cmd_list->get_device()->get_api();

      if (first_hit) {
        std::stringstream stream;
        stream << "[RenoDX] DL2 replacement hit: " << PRINT_CRC32(shader_hash)
               << " api=" << (api == reshade::api::device_api::d3d11 ? "d3d11" : "d3d12");

        bool ad_constant_pending = false;
        if (api == reshade::api::device_api::d3d11) {
          auto* context = reinterpret_cast<ID3D11DeviceContext*>(cmd_list->get_native());
          if (context != nullptr) {
            ID3D11ShaderResourceView* srvs[2] = {};
            ID3D11RenderTargetView* rtv = nullptr;
            context->PSGetShaderResources(0, 2, srvs);
            context->OMGetRenderTargets(1, &rtv, nullptr);
            LogDl2Dx11AuditBinding(&stream, "t0", DescribeDl2Dx11Srv(srvs[0]));
            LogDl2Dx11AuditBinding(&stream, "t1", DescribeDl2Dx11Srv(srvs[1]));
            LogDl2Dx11AuditBinding(&stream, "rtv0", DescribeDl2Dx11Rtv(rtv));
            if (srvs[0] != nullptr) srvs[0]->Release();
            if (srvs[1] != nullptr) srvs[1]->Release();
            if (rtv != nullptr) rtv->Release();

            if (shader_hash == 0xAD085E81) {
              ad_constant_pending = TryAppendDl2Dx11AdConstant(context, &stream);
            }
          }
        }

        reshade::log::message(reshade::log::level::info, stream.str().c_str());
        if (ad_constant_pending) {
          // Let the next frame retry the constant lookup instead of losing it.
          const std::scoped_lock lock(hit_mutex);
          logged_hashes.erase(shader_hash);
        }
      }

      // DX12: report which per-format ordinal this pass writes into (deduplicated
      // per (shader_hash, resource.handle) so we don't flood the log).
      if (api != reshade::api::device_api::d3d11) {
        uint64_t rtv_handle = 0;
        {
          const std::scoped_lock lock(dl2_probe_mutex);
          if (const auto it = dl2_current_rtv.find(reinterpret_cast<uint64_t>(cmd_list)); it != dl2_current_rtv.end()) {
            rtv_handle = it->second;
          }
        }
        if (rtv_handle != 0) {
          auto* device = cmd_list->get_device();
          const auto view = reshade::api::resource_view{.handle = rtv_handle};
          const auto resource = device->get_resource_from_view(view);
          if (resource.handle != 0) {
            if (shader_hash == 0xBFFC45AC) {
              dl2_ui_composite_resource.store(resource.handle, std::memory_order_release);
            }
            bool log_target = false;
            {
              static std::unordered_set<uint64_t> logged_targets;
              const uint64_t key = (static_cast<uint64_t>(shader_hash) << 32) ^ resource.handle;
              const std::scoped_lock lock(hit_mutex);
              log_target = logged_targets.insert(key).second;
            }
            if (log_target) {
              const auto rdesc = device->get_resource_desc(resource);
              const auto rviewdesc = device->get_resource_view_desc(view);
              Dl2RtProbeInfo probe_info;
              bool found = false;
              {
                const std::scoped_lock lock(dl2_probe_mutex);
                if (const auto it = dl2_rt_ordinals.find(resource.handle); it != dl2_rt_ordinals.end()) {
                  probe_info = it->second;
                  found = true;
                }
              }
              std::stringstream rt;
              rt << "[RenoDX] DL2 DX12 color-chain target: " << PRINT_CRC32(shader_hash)
                 << " res_format=" << rdesc.texture.format
                 << " view_format=" << rviewdesc.format
                 << " size=" << rdesc.texture.width << "x" << rdesc.texture.height
                 << " resource=0x" << std::hex << resource.handle << std::dec;
              if (!found) {
                rt << " fmt_index=unknown";
              } else {
                rt << " all_idx=" << probe_info.all_size_ordinal
                   << " sc_idx=" << probe_info.swapchain_all_ordinal
                   << " large_idx=" << probe_info.large_ordinal;
              }
              reshade::log::message(reshade::log::level::info, rt.str().c_str());
            }
          }
        }
      }
      return true;
    };
  }
}

void InstallDl2Dx11ColorPathAudit() {
  constexpr uint32_t audit_shader_hashes[] = {0x3E36DA5B, 0x268BAB6D, 0xAD085E81, 0xBFFC45AC};
  for (const auto shader_hash : audit_shader_hashes) {
    if (auto shader = custom_shaders.find(shader_hash); shader != custom_shaders.end()) {
      const auto prior_on_draw = shader->second.on_draw;
      shader->second.on_draw = [shader_hash, prior_on_draw](reshade::api::command_list* cmd_list) {
        if (prior_on_draw != nullptr && !prior_on_draw(cmd_list)) return false;
        AuditDl2Dx11ColorPath(shader_hash, cmd_list);
        return true;
      };
    }
  }
}

void ArmDl2Dx11ColorPathAudit() {
  ClearDl2Dx11ConstantSamples();
  dl2_dx11_audit_generation.fetch_add(1u, std::memory_order_acq_rel);
  RegisterDl2Dx11ConstantObservers();
  dl2_dx11_audit_count.store(0, std::memory_order_release);
  dl2_dx11_audit_mode.store(Dl2Dx11AuditMode::COLOR_PATH, std::memory_order_release);
  reshade::log::message(
      reshade::log::level::info,
      "[RenoDX] DL2 DX11 color-path audit armed by user (0x3E36DA5B, 0x268BAB6D, 0xAD085E81; budget=256 draws).");
}

void ArmDl2Dx11AdPathAudit() {
  ClearDl2Dx11ConstantSamples();
  dl2_dx11_audit_generation.fetch_add(1u, std::memory_order_acq_rel);
  RegisterDl2Dx11ConstantObservers();
  dl2_dx11_audit_count.store(0, std::memory_order_release);
  dl2_dx11_audit_mode.store(Dl2Dx11AuditMode::AD_PATH, std::memory_order_release);
  reshade::log::message(
      reshade::log::level::info,
      "[RenoDX] DL2 DX11 ad-path audit armed by user (0xAD085E81; budget=64 draws).");
}

void ArmDl2Dx11BffcPathAudit() {
  UnregisterDl2Dx11ConstantObservers();
  ClearDl2Dx11ConstantSamples();
  dl2_dx11_audit_generation.fetch_add(1u, std::memory_order_acq_rel);
  dl2_dx11_audit_count.store(0, std::memory_order_release);
  dl2_dx11_audit_mode.store(Dl2Dx11AuditMode::BFFC_PATH, std::memory_order_release);
  reshade::log::message(
      reshade::log::level::info,
      "[RenoDX] DL2 DX11 bffc-path audit armed by user (0xBFFC45AC; budget=64 draws).");
}

void OnDestroyDl2Dx11AuditSwapchain(reshade::api::swapchain* /*swapchain*/, bool /*resize*/) {
  DisarmDl2Dx11Audit();
  dl2_dx11_audit_count.store(0, std::memory_order_release);
}

// 0x80C96448 (and 0x78142288) blend onto 3E_RT using Screen blend
// (source=one_minus_dest_color, dest=one). Once 3E_RT is upgraded to FP16
// and 0x3E36DA5B outputs >1.0, (1 - dest) becomes negative and turns highlights
// purple/inverted. Switch those pipelines to safe additive (one + one).
static std::mutex dl2_blend_mutex;
static std::atomic<uint32_t> dl2_blend_replacement_count{0};
static renodx::utils::cross_addon::unordered_map<uint64_t, uint64_t> dl2_blend_replacement_pipelines;
static renodx::utils::cross_addon::unordered_map<uint64_t, uint32_t> dl2_pipeline_ps_hashes;

// 0x80C96448 blends Bloom onto 3E_RT using hardware Screen blend
// (source=one_minus_dest_color, dest=one). Once 3E_RT is FP16 and >1.0,
// (1 - dest) becomes negative and crushes lights / turns highlights purple.
// Patch in-place in create_pipeline, with an init_pipeline + bind_pipeline
// fallback in case DX12 loads the PSO from an ID3D12PipelineLibrary cache.
bool OnCreateDl2Pipeline(
    reshade::api::device* /*device*/,
    reshade::api::pipeline_layout /*layout*/,
    uint32_t subobject_count,
    const reshade::api::pipeline_subobject* subobjects) {
  static std::atomic_bool logged_first_call = false;
  if (!logged_first_call.exchange(true, std::memory_order_relaxed)) {
    reshade::log::message(reshade::log::level::info, "[RenoDX] DL2 create_pipeline: active");
  }
  if (dl2_enable_blend_patch < 0.5f) return false;
  if (subobjects == nullptr || subobject_count == 0) return false;

  uint32_t ps_hash = 0;
  reshade::api::blend_desc* blend_desc = nullptr;
  for (uint32_t i = 0; i < subobject_count; ++i) {
    if (subobjects[i].type == reshade::api::pipeline_subobject_type::pixel_shader && subobjects[i].data != nullptr) {
      const auto* shader = static_cast<const reshade::api::shader_desc*>(subobjects[i].data);
      if (shader->code != nullptr && shader->code_size > 0) {
        ps_hash = renodx::utils::hash::ComputeCRC32(
            static_cast<const uint8_t*>(shader->code),
            shader->code_size);
      }
    } else if (subobjects[i].type == reshade::api::pipeline_subobject_type::blend_state && subobjects[i].data != nullptr) {
      blend_desc = static_cast<reshade::api::blend_desc*>(subobjects[i].data);
    }
  }

  if (blend_desc == nullptr) return false;
  if (ps_hash != 0x78142288 && ps_hash != 0x80C96448) return false;

  bool modified = false;
  for (uint32_t rt = 0; rt < 8; ++rt) {
    if (blend_desc->blend_enable[rt]
        && blend_desc->source_color_blend_factor[rt] == reshade::api::blend_factor::one_minus_dest_color
        && blend_desc->dest_color_blend_factor[rt] == reshade::api::blend_factor::one) {
      blend_desc->source_color_blend_factor[rt] = reshade::api::blend_factor::one;
      modified = true;
    }
  }
  if (modified) {
    std::stringstream s;
    s << "[RenoDX] DL2 create_pipeline: patched one_minus_dest_color -> one (ps="
      << PRINT_CRC32(ps_hash) << ")";
    reshade::log::message(reshade::log::level::info, s.str().c_str());
  }
  return modified;
}

void OnInitDl2Pipeline(
    reshade::api::device* device,
    reshade::api::pipeline_layout layout,
    uint32_t subobject_count,
    const reshade::api::pipeline_subobject* subobjects,
    reshade::api::pipeline pipeline) {
  static thread_local bool in_init_dl2_pipeline = false;
  if (in_init_dl2_pipeline) return;
  if (dl2_enable_blend_patch < 0.5f) return;
  if (device == nullptr || subobjects == nullptr || subobject_count == 0 || pipeline.handle == 0) return;

  uint32_t ps_hash = 0;
  const reshade::api::blend_desc* orig_blend = nullptr;
  uint32_t blend_subobject_index = UINT32_MAX;
  for (uint32_t i = 0; i < subobject_count; ++i) {
    if (subobjects[i].type == reshade::api::pipeline_subobject_type::pixel_shader && subobjects[i].data != nullptr) {
      const auto* shader = static_cast<const reshade::api::shader_desc*>(subobjects[i].data);
      if (shader->code != nullptr && shader->code_size > 0) {
        ps_hash = renodx::utils::hash::ComputeCRC32(
            static_cast<const uint8_t*>(shader->code),
            shader->code_size);
      }
    } else if (subobjects[i].type == reshade::api::pipeline_subobject_type::blend_state && subobjects[i].data != nullptr) {
      orig_blend = static_cast<const reshade::api::blend_desc*>(subobjects[i].data);
      blend_subobject_index = i;
    }
  }

  if (ps_hash != 0) {
    const std::scoped_lock lock(dl2_blend_mutex);
    dl2_pipeline_ps_hashes[pipeline.handle] = ps_hash;
  }

  if (orig_blend == nullptr || blend_subobject_index == UINT32_MAX) return;
  if (ps_hash != 0x78142288 && ps_hash != 0x80C96448) return;

  reshade::api::blend_desc patched_blend = *orig_blend;
  bool needs_patch = false;
  for (uint32_t rt = 0; rt < 8; ++rt) {
    if (patched_blend.blend_enable[rt]
        && patched_blend.source_color_blend_factor[rt] == reshade::api::blend_factor::one_minus_dest_color
        && patched_blend.dest_color_blend_factor[rt] == reshade::api::blend_factor::one) {
      patched_blend.source_color_blend_factor[rt] = reshade::api::blend_factor::one;
      needs_patch = true;
    }
  }
  if (!needs_patch) return;

  std::vector<reshade::api::pipeline_subobject> copied_subobjects(subobjects, subobjects + subobject_count);
  copied_subobjects[blend_subobject_index].data = &patched_blend;

  reshade::api::pipeline replacement = {0};
  in_init_dl2_pipeline = true;
  const bool created = device->create_pipeline(
      layout,
      static_cast<uint32_t>(copied_subobjects.size()),
      copied_subobjects.data(),
      &replacement);
  in_init_dl2_pipeline = false;

  if (created && replacement.handle != 0) {
    {
      const std::scoped_lock lock(dl2_blend_mutex);
      dl2_blend_replacement_pipelines[pipeline.handle] = replacement.handle;
      dl2_blend_replacement_count.fetch_add(1, std::memory_order_release);
    }
    std::stringstream s;
    s << "[RenoDX] DL2 init_pipeline: created additive replacement PSO for one_minus_dest_color (ps="
      << PRINT_CRC32(ps_hash) << ")";
    reshade::log::message(reshade::log::level::info, s.str().c_str());
  }
}

void OnBindDl2Pipeline(
    reshade::api::command_list* cmd_list,
    reshade::api::pipeline_stage stages,
    reshade::api::pipeline pipeline) {
  static thread_local bool in_bind_dl2_pipeline = false;
  if (in_bind_dl2_pipeline || cmd_list == nullptr || pipeline.handle == 0) return;

  if (custom_ui_probe >= 0.5f && (stages & reshade::api::pipeline_stage::pixel_shader) != 0) {
    uint32_t ps_hash = 0;
    {
      const std::scoped_lock lock(dl2_blend_mutex);
      if (const auto it = dl2_pipeline_ps_hashes.find(pipeline.handle); it != dl2_pipeline_ps_hashes.end()) {
        ps_hash = it->second;
      }
    }
    if (ps_hash != 0 && custom_shaders.find(ps_hash) == custom_shaders.end()) {
      uint64_t rtv_handle = 0;
      {
        const std::scoped_lock lock(dl2_probe_mutex);
        if (const auto it = dl2_current_rtv.find(reinterpret_cast<uint64_t>(cmd_list)); it != dl2_current_rtv.end()) {
          rtv_handle = it->second;
        }
      }
      if (rtv_handle != 0 && cmd_list->get_device() != nullptr) {
        auto* device = cmd_list->get_device();
        const auto view = reshade::api::resource_view{.handle = rtv_handle};
        const auto resource = device->get_resource_from_view(view);
        if (resource.handle != 0) {
          const auto rdesc = device->get_resource_desc(resource);
          const auto rviewdesc = device->get_resource_view_desc(view);
          const bool is_ui_composite = (resource.handle == dl2_ui_composite_resource.load(std::memory_order_acquire));
          const bool is_fullscreen = (rdesc.texture.width >= 1280u && rdesc.texture.height >= 720u);
          const bool is_10bit_or_rgba8 =
              (rdesc.texture.format == reshade::api::format::r10g10b10a2_unorm
               || rdesc.texture.format == reshade::api::format::r8g8b8a8_typeless
               || rdesc.texture.format == reshade::api::format::r8g8b8a8_unorm
               || rdesc.texture.format == reshade::api::format::r8g8b8a8_unorm_srgb);
          if (is_ui_composite || (is_fullscreen && is_10bit_or_rgba8)) {
            static std::mutex ui_probe_log_mutex;
            static std::unordered_set<uint64_t> logged_ui_candidates;
            const uint64_t key = (static_cast<uint64_t>(ps_hash) << 16)
                               ^ (static_cast<uint64_t>(rviewdesc.format) << 8)
                               ^ (is_ui_composite ? 1ull : 0ull);
            bool first = false;
            {
              const std::scoped_lock lock(ui_probe_log_mutex);
              first = logged_ui_candidates.insert(key).second;
            }
            if (first) {
              std::stringstream s;
              s << "[RenoDX] DL2 unhooked PS candidate: " << PRINT_CRC32(ps_hash)
                << " tag=" << (is_ui_composite ? "UI_COMPOSITE" : (rdesc.texture.format == reshade::api::format::r10g10b10a2_unorm ? "SWAPCHAIN_10BIT" : "RGBA8_FULLSCREEN"))
                << " res_format=" << rdesc.texture.format
                << " view_format=" << rviewdesc.format
                << " size=" << rdesc.texture.width << "x" << rdesc.texture.height;
              reshade::log::message(reshade::log::level::info, s.str().c_str());
            }
          }
        }
      }
    }
  }

  if (shader_injection.tone_map_type < 0.5f) return;
  if (dl2_blend_replacement_count.load(std::memory_order_acquire) == 0) return;

  uint64_t replacement_handle = 0;
  {
    const std::scoped_lock lock(dl2_blend_mutex);
    if (const auto it = dl2_blend_replacement_pipelines.find(pipeline.handle);
        it != dl2_blend_replacement_pipelines.end()) {
      replacement_handle = it->second;
    }
  }
  if (replacement_handle == 0) return;

  in_bind_dl2_pipeline = true;
  cmd_list->bind_pipeline(stages, reshade::api::pipeline{.handle = replacement_handle});
  in_bind_dl2_pipeline = false;
}

void OnDestroyDl2Pipeline(reshade::api::device* device, reshade::api::pipeline pipeline) {
  if (pipeline.handle == 0) return;
  uint64_t replacement_handle = 0;
  {
    const std::scoped_lock lock(dl2_blend_mutex);
    dl2_pipeline_ps_hashes.erase(pipeline.handle);
    if (const auto it = dl2_blend_replacement_pipelines.find(pipeline.handle);
        it != dl2_blend_replacement_pipelines.end()) {
      replacement_handle = it->second;
      dl2_blend_replacement_pipelines.erase(it);
      dl2_blend_replacement_count.fetch_sub(1, std::memory_order_release);
    }
  }
  if (replacement_handle != 0 && device != nullptr) {
    device->destroy_pipeline(reshade::api::pipeline{.handle = replacement_handle});
  }
}

}  // namespace

extern "C" __declspec(dllexport) constexpr const char* NAME = "RenoDX";
extern "C" __declspec(dllexport) constexpr const char* DESCRIPTION = "RenoDX for Dying Light 2";

BOOL APIENTRY DllMain(HMODULE h_module, DWORD fdw_reason, LPVOID lpv_reserved) {
  switch (fdw_reason) {
    case DLL_PROCESS_ATTACH:
      if (!reshade::register_addon(h_module)) return FALSE;

      renodx::mods::shader::allow_multiple_push_constants = true;
      renodx::mods::shader::force_pipeline_cloning = true;
      // Inject b13 via a 2-DWORD root CBV instead of 24-DWORD push constants,
      // and skip DL2's small DX12 root signatures (size <= 5) which break
      // directional shadows when mutated (confirmed via Dx12InjectFilter=5).
      // All replacement shaders use the larger shared root signatures
      // (sizes 9, 13, 17, 25; skipping 25 or 17 crashes pipeline creation).
      renodx::mods::shader::use_root_signature_cbv = true;
      renodx::mods::shader::on_create_pipeline_layout =
          [](reshade::api::device* device, std::span<reshade::api::pipeline_layout_param> params) {
            if (device == nullptr || device->get_api() != reshade::api::device_api::d3d12) return true;
            if (params.size() <= 5u) return false;
            uint32_t total_dwords = 0;
            for (const auto& param : params) {
              switch (param.type) {
                case reshade::api::pipeline_layout_param_type::push_constants:
                  total_dwords += param.push_constants.count;
                  break;
                case reshade::api::pipeline_layout_param_type::push_descriptors:
                case reshade::api::pipeline_layout_param_type::push_descriptors_with_ranges:
                  total_dwords += 2u;
                  break;
                default:
                  total_dwords += 1u;
                  break;
              }
            }
            return (total_dwords + 2u) <= 64u;
          };
      // Match the register used by shared.h (b13, space50 for DX12). The old
      // DX12 path set this explicitly; leaving it at the auto-selected b0
      // causes replacement pipelines to be built against the wrong layout.
      renodx::mods::shader::expected_constant_buffer_index = 13;

      renodx::mods::swapchain::v2::SetUseHDR10(true);
      renodx::mods::swapchain::v2::prevent_full_screen = false;
      renodx::mods::swapchain::v2::force_borderless = false;
      renodx::mods::swapchain::v2::swapchain_proxy_compatibility_mode = false;
      renodx::mods::swapchain::v2::expected_constant_buffer_index = 13;
      renodx::mods::swapchain::v2::expected_constant_buffer_space = 50;
      renodx::mods::swapchain::v2::use_resource_cloning = true;

      renodx::mods::swapchain::v2::swap_chain_proxy_shaders = {
          {reshade::api::device_api::d3d11,
           {.vertex_shader = __swap_chain_proxy_vertex_shader_dx11,
            .pixel_shader = __swap_chain_proxy_pixel_shader_dx11}},
          {reshade::api::device_api::d3d12,
           {.vertex_shader = __swap_chain_proxy_vertex_shader_dx12,
            .pixel_shader = __swap_chain_proxy_pixel_shader_dx12}},
      };

      // Devkit color-path trace (0x3E36DA5B / 0x268BAB6D / 0xAD085E81) proved
      // the 203-nit ceiling is the RGBA8 UNORM view on the tone-map outputs:
      // both passes saturate into r8g8b8a8_typeless targets whose live pixels
      // top out at exactly 1.0, while the upstream r11g11b10_float scene target
      // reaches 6e4. The RGB10A2 targets peak at 0.99 and are not the chain.
      //
      // Disabled: index 4..7 taken from a devkit-mode trace hit GBuffer/material
      // targets once the addon changed resource creation order (purple textured
      // overlay + clipped highlights). Re-enable only with indices confirmed in
      // the SAME process as the addon, via the on_draw color-chain RT probe below.
      //
      // Confirmed in-process via OnInitDl2RenderTargetProbe + on_draw probe:
      // In every swapchain generation, the first two backbuffer-sized
      // r8g8b8a8_typeless targets with usage=0x1ccc (render_target |
      // unordered_access) are 0x3E36DA5B (ToneMap, index 0) and 0x268BAB6D
      // (LUT, index 1). Upgrade both in-place with hot_swap=true (DX12
      // cloning is unsupported/crashes) so >1.0 HDR highlights survive to
      // 0xAD085E81.
      // Note: all DX12 RGBA8 upgrade rules (0x1ccc typeless, unorm, unorm_srgb)
      // are appended dynamically in OnDl2ProbeInitSwapchain locked to exact active
      // backbuffer dimensions via SetUpgradeInfos. That avoids both creation-order
      // ordinal drift and collisions with smaller shadow/AO/G-Buffer/DLSS targets.

      reshade::register_event<reshade::addon_event::init_device>(OnInitDevice);
      break;

    case DLL_PROCESS_DETACH:
      DisarmDl2Dx11Audit();
      reshade::unregister_event<reshade::addon_event::init_device>(OnInitDevice);
      break;
  }

  renodx::utils::settings::Use(fdw_reason, &settings, &OnPresetOff);
  if (fdw_reason == DLL_PROCESS_DETACH) {
    reshade::unregister_event<reshade::addon_event::init_device>(ConfigureDl2Dx11ResourceUpgrades);
    reshade::unregister_event<reshade::addon_event::init_resource>(OnInitDl2RenderTargetProbe);
    reshade::unregister_event<reshade::addon_event::init_swapchain>(OnDl2ProbeInitSwapchain);
    reshade::unregister_event<reshade::addon_event::destroy_swapchain>(OnDestroyDl2Dx11AuditSwapchain);
    reshade::unregister_event<reshade::addon_event::bind_render_targets_and_depth_stencil>(OnDl2BindRenderTargets);
    reshade::unregister_event<reshade::addon_event::create_pipeline>(OnCreateDl2Pipeline);
    reshade::unregister_event<reshade::addon_event::init_pipeline>(OnInitDl2Pipeline);
    reshade::unregister_event<reshade::addon_event::bind_pipeline>(OnBindDl2Pipeline);
    reshade::unregister_event<reshade::addon_event::destroy_pipeline>(OnDestroyDl2Pipeline);
  }
    renodx::mods::swapchain::v2::Use(fdw_reason, &shader_injection);
  if (fdw_reason == DLL_PROCESS_ATTACH) {
    // Register after swapchain_v2 so its per-device upgrade list is installed
    // first and this DX11-only override runs afterwards.
    reshade::register_event<reshade::addon_event::init_device>(ConfigureDl2Dx11ResourceUpgrades);
    reshade::register_event<reshade::addon_event::init_resource>(OnInitDl2RenderTargetProbe);
    reshade::register_event<reshade::addon_event::init_swapchain>(OnDl2ProbeInitSwapchain);
    reshade::register_event<reshade::addon_event::destroy_swapchain>(OnDestroyDl2Dx11AuditSwapchain);
    reshade::register_event<reshade::addon_event::bind_render_targets_and_depth_stencil>(OnDl2BindRenderTargets);
    reshade::register_event<reshade::addon_event::create_pipeline>(OnCreateDl2Pipeline);
    reshade::register_event<reshade::addon_event::init_pipeline>(OnInitDl2Pipeline);
    reshade::register_event<reshade::addon_event::bind_pipeline>(OnBindDl2Pipeline);
    reshade::register_event<reshade::addon_event::destroy_pipeline>(OnDestroyDl2Pipeline);
  }
  if (fdw_reason == DLL_PROCESS_ATTACH) {
    // Keep the DX11 resource-chain diagnostics scoped to the proven color-path
    // shaders plus the separately armed BFFC investigation target.
    InstallDl2Dx11ColorPathAudit();
    InstallReplacementHitLogging();
  }

  static constexpr uint32_t dl2_core_shader_hashes[] = {
      0x3E36DA5B,  // scene tone mapper
      0x268BAB6D,  // LUT / grade
      0xAD085E81,  // gamma (pow)
      0xBFFC45AC,  // blit
      0xEB0D2084,  // volumetric fog
      0xC0509F0A,  // auto exposure adapt
      0x579DE1D7,  // auto exposure extract
      0x78142288,  // bloom
  };
  static renodx::mods::shader::CustomShaders no_custom_shaders = {};
  static renodx::mods::shader::CustomShaders filtered_custom_shaders = {};

  const bool use_custom_shaders = dl2_enable_custom_shaders >= 0.5f;
  const auto disabled_index = static_cast<std::size_t>(dl2_disable_core_shader + 0.5f);
  const bool has_disabled_shader = disabled_index > 0
                                   && disabled_index <= (sizeof(dl2_core_shader_hashes) / sizeof(dl2_core_shader_hashes[0]));
  if (has_disabled_shader) {
    filtered_custom_shaders = custom_shaders;
    filtered_custom_shaders.erase(dl2_core_shader_hashes[disabled_index - 1]);
  }

  if (fdw_reason == DLL_PROCESS_ATTACH) {
    std::stringstream stream;
    stream << "[RenoDX] DL2 custom shader replacements: ";
    if (!use_custom_shaders) {
      stream << "disabled by setting.";
    } else if (has_disabled_shader) {
      stream << "all except 0x" << std::hex << dl2_core_shader_hashes[disabled_index - 1] << std::dec << ".";
    } else {
      stream << "enabled.";
    }
    reshade::log::message(reshade::log::level::info, stream.str().c_str());
  }

  if (fdw_reason == DLL_PROCESS_ATTACH) {
    // Paper white is the single most confusing thing about this port: the mod
    // writes PQ directly while vanilla writes SDR and lets Windows scale it,
    // so a fixed 203 nit white is legitimately dimmer than the game looks
    // without the addon. Spell the relationship out in the log instead of
    // letting it read as a brightness regression.
    std::stringstream stream;
    const float paper_white = shader_injection.diffuse_white_nits > 0.f ? shader_injection.diffuse_white_nits : 203.f;
    const bool vanilla_mapper = shader_injection.tone_map_type < 0.5f;
    stream << "[RenoDX] DL2 paper white: composite 1.0 -> "
           << paper_white
           << " nits, peak -> " << shader_injection.peak_white_nits
           << " nits (headroom " << (shader_injection.peak_white_nits / paper_white)
           << "x), tone mapper = " << (vanilla_mapper ? "Vanilla" : "Vanilla+");
    if (vanilla_mapper) {
      // 0x3E36DA5B keeps vanilla's saturate in this mode, so the whole image is
      // display referred and nothing can exceed 1.0. Peak is then dead weight
      // and the brightest pixel in the game is exactly paper white.
      stream << " (saturates at 1.0, so the image tops out at " << paper_white
             << " nits and Peak Brightness is unused; switch to Vanilla+ for HDR highlights)";
    } else {
      stream << " (unbounded, highlights land at Peak Brightness)";
    }
    stream << ". Vanilla is SDR and Windows multiplies it by the 'SDR content brightness' slider, so it is not a 203 nit reference. "
              "If the image reads darker than vanilla, raise Tone Mapping -> Game Brightness toward that slider's nits; "
              "Windows HDR must be enabled or the PQ output will look washed out.";
    reshade::log::message(reshade::log::level::info, stream.str().c_str());

    // Make the configured slot rules visible in the log. With index == -1 the
    // typeless rules silently matched nothing in DX12 and the whole 0x3E ->
    // 0x268 chain stayed RGBA8, so this is worth printing on every attach.
    std::stringstream upgrade_stream;
    upgrade_stream << "[RenoDX] DL2 scene target upgrades: ";
    for (const auto& info : renodx::mods::swapchain::v2::resource_upgrade_infos) {
      upgrade_stream << '[' << static_cast<uint32_t>(info.old_format)
                     << "->" << static_cast<uint32_t>(info.new_format)
                     << " slot=" << info.index
                     << " ignore_size=" << (info.ignore_size ? 1 : 0)
                     << " hot_swap=" << (info.use_resource_view_hot_swap ? 1 : 0) << "] ";
    }
    reshade::log::message(reshade::log::level::info, upgrade_stream.str().c_str());
  }

  const auto& active_custom_shaders = !use_custom_shaders
                                          ? no_custom_shaders
                                      : has_disabled_shader
                                          ? filtered_custom_shaders
                                          : custom_shaders;
  static bool shader_mod_attached = false;
  if (fdw_reason == DLL_PROCESS_ATTACH && use_custom_shaders) {
    renodx::mods::shader::Use(fdw_reason, active_custom_shaders, &shader_injection);
    shader_mod_attached = true;
  } else if (fdw_reason == DLL_PROCESS_DETACH && shader_mod_attached) {
    renodx::mods::shader::Use(fdw_reason, active_custom_shaders, &shader_injection);
    shader_mod_attached = false;
  }

  if (fdw_reason == DLL_PROCESS_DETACH) {
    reshade::unregister_addon(h_module);
  }

  return TRUE;
}
